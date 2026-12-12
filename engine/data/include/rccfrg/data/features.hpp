#pragma once

// Выключатели возможностей движка (шаг M14b, решения 4, 5 и 7 плана M14). В файле проекта — объект "features":
// пишется только то, что не по умолчанию; по умолчанию всё включено (проект без объекта — всё включено), кроме записи
// ввода в собранной игре (M16c, решение 16 плана M16) — она включается:
//
//   "features": { "weather": false, "battle": false, "inputRecording": true }
//
// Выключенная возможность ничего не стоит: её система в игре не создаётся, команды событий пропускаются (одно
// предупреждение в лог на команду), функции API плагинов ничего не делают и возвращают undefined, строки настроек
// игрока о ней скрыты. Редактор прячет её команды из палитры, её поля и разделы — серые, «Проверка» предупреждает о
// местах, где она ещё используется, сборка «только нужные файлы» не берёт файлы, нужные только ей.
//
// Таблица возможностей (featureTable) — одна на движок и редактор: ID (ключ JSON и имя поля Features), окно
// («Геймплей», «Технологии», «Графика»), уровень API плагинов, с которого возможность есть, её команды событий и
// возможность, без которой эта не работает (встречи без боя). Новая возможность — поле Features, строка таблицы и
// термины редактора "feature.<ID>" и "feature.<ID>Hint" (сквозное правило 1 плана M14).

#include <rccfrg/core/reflect.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace rccfrg::data {

// Окно редактора, в разделе «Возможности» которого выключатель (ID — как у окна: "gameplay"…).
enum class FeatureArea : std::uint8_t { Gameplay, Technology, Graphics };

struct Features {
    // Геймплей.
    bool battle = true; // бой: команды «Бой» и «Побег врага», хуки и события боя, встречи
    bool encounters = true; // случайные встречи на картах
    bool dash = true; // бег
    bool dayTime = true; // часы игры, команда «Время», time.*
    bool saves = true; // сохранения: меню, титул, команды, автосохранение
    bool autosave = true; // автосохранение при переходе на карту
    bool menuItems = true; // пункты главного меню
    bool menuSkills = true;
    bool menuEquipment = true;
    bool menuStatus = true;
    bool menuFormation = true;
    // Технологии.
    bool plugins = true; // плагины JavaScript
    bool virtualGamepad = true; // экранный геймпад телефона
    bool debugPanel = true; // панель отладки F3 в собранной игре
    bool positionalSound = true; // позиционный звук (M15b): источники звука страниц, позиция у команды «Звук»
    bool soundEffects = true; // эффекты звука (M15c): акустика карт, команда «Эффект звука», audio.setEffect
    bool midi = true; // музыка и звуки из файлов MIDI и SoundFont (M15d)
    // Запись ввода в собранной игре (M16c): записи двух последних запусков в user://, «Сохранить запись…» в настройках.
    // Единственная выключенная по умолчанию.
    bool inputRecording = false;
    // Графика.
    bool particles = true; // эффекты частиц: команда «Частицы», частицы страниц, particles.*, погода-эффект
    bool weather = true; // погода карт, команда «Погода», weather.*, гром
    bool screenEffects = true; // тон, вспышка, размытие и волна мира: команды и screen.tint/flash/effect
    bool lighting = true; // освещение и тени карт, свет страниц и тайлов, команда «Свет», lights.*
    bool parallax = true; // слои параллакса карт и команда «Параллакс»
    bool pluginShaders = true; // фильтры и материалы плагинов: команда «Фильтр экрана», shaders.*
    bool saveThumbnails = true; // миниатюры кадра в слотах сохранения
    bool dissolve = true; // переход «растворение» (выключено — затемнение)

    friend bool operator==(const Features&, const Features&) = default;

    // Всё по умолчанию (объекта "features" в файле проекта нет): включено всё, кроме записи ввода.
    [[nodiscard]] bool allEnabled() const noexcept { return *this == Features{}; }
};

// В JSON — только не по умолчанию (omitDefault: у всех, кроме inputRecording, значение по умолчанию — true).
RCCFRG_REFLECT(Features, RCCFRG_FIELD(battle, core::omitDefault()), RCCFRG_FIELD(encounters, core::omitDefault()),
               RCCFRG_FIELD(dash, core::omitDefault()), RCCFRG_FIELD(dayTime, core::omitDefault()),
               RCCFRG_FIELD(saves, core::omitDefault()), RCCFRG_FIELD(autosave, core::omitDefault()),
               RCCFRG_FIELD(menuItems, core::omitDefault()), RCCFRG_FIELD(menuSkills, core::omitDefault()),
               RCCFRG_FIELD(menuEquipment, core::omitDefault()), RCCFRG_FIELD(menuStatus, core::omitDefault()),
               RCCFRG_FIELD(menuFormation, core::omitDefault()), RCCFRG_FIELD(plugins, core::omitDefault()),
               RCCFRG_FIELD(virtualGamepad, core::omitDefault()), RCCFRG_FIELD(debugPanel, core::omitDefault()),
               RCCFRG_FIELD(positionalSound, core::omitDefault()), RCCFRG_FIELD(soundEffects, core::omitDefault()),
               RCCFRG_FIELD(midi, core::omitDefault()), RCCFRG_FIELD(inputRecording, core::omitDefault()),
               RCCFRG_FIELD(particles, core::omitDefault()), RCCFRG_FIELD(weather, core::omitDefault()),
               RCCFRG_FIELD(screenEffects, core::omitDefault()), RCCFRG_FIELD(lighting, core::omitDefault()),
               RCCFRG_FIELD(parallax, core::omitDefault()), RCCFRG_FIELD(pluginShaders, core::omitDefault()),
               RCCFRG_FIELD(saveThumbnails, core::omitDefault()), RCCFRG_FIELD(dissolve, core::omitDefault()))

// Уровень API плагинов, с которого есть выключатели (группа features, поле манифеста "features").
inline constexpr int kFeaturesApiLevel = 5;

struct FeatureInfo {
    std::string_view id; // ключ JSON и имя поля Features
    FeatureArea area = FeatureArea::Gameplay;
    bool Features::*flag = nullptr;
    int since = kFeaturesApiLevel; // уровень API плагинов, с которого возможность есть
    std::span<const std::string_view> commands; // команды событий возможности ("weather")
    std::string_view needs; // ID возможности, без которой эта не работает; пусто — нет такой
};

// Все возможности по порядку разделов «Возможности» (внутри окна — как в таблице).
[[nodiscard]] std::span<const FeatureInfo> featureTable() noexcept;
[[nodiscard]] const FeatureInfo* findFeature(std::string_view id) noexcept;
// "gameplay", "technology", "graphics".
[[nodiscard]] std::string_view featureAreaId(FeatureArea area) noexcept;
// Название возможности и её окна на языке сообщений (core::msg): «Погода», «Графика».
[[nodiscard]] std::string featureTitle(const FeatureInfo& info);
[[nodiscard]] std::string featureAreaTitle(FeatureArea area);
// Возможность команды событий "cmd" ("weather" → погода); nullptr — команда есть всегда.
[[nodiscard]] const FeatureInfo* commandFeature(std::string_view cmd) noexcept;

// Флажок возможности (без учёта той, без которой она не работает).
[[nodiscard]] inline bool featureFlag(const Features& features, const FeatureInfo& info) noexcept {
    return features.*(info.flag);
}
// Возможность работает: её флажок и флажок той, без которой она не работает.
[[nodiscard]] bool featureEnabled(const Features& features, const FeatureInfo& info) noexcept;
// То же по ID; неизвестный ID — false (такой возможности у движка нет).
[[nodiscard]] bool featureEnabled(const Features& features, std::string_view id) noexcept;
// Флажок возможности по ID (запись выключателя); false — нет такой возможности.
bool setFeature(Features& features, std::string_view id, bool enabled) noexcept;

} // namespace rccfrg::data
