#pragma once

// Ссылки данных проекта на файлы ресурсов (решение 2 плана M6d): картинки, звук, шрифт, листы
// персонажей, скин окон. Разборщики данных проверяют формат записей, но не файлы, на которые они
// ссылаются: опечатка в пути была видна только в игре. Здесь — все ссылки с местом (файл данных и
// путь до поля, как в сообщениях разборщиков) и их проверка — часть проверки проекта (checkProject).
// Тот же список — основа отбора файлов в архив собранной игры (сборщик, «только нужные файлы»).

#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

enum class AssetKind : std::uint8_t {
    Image, // PNG
    Audio, // Ogg Vorbis, WAV, MP3, FLAC (M15a) или MIDI (M15d)
    SoundFont, // SoundFont 2 (.sf2) мелодий MIDI (M15d) — audio::SoundFont разбирает его целиком
    Font, // TTF или OTF
    CharacterMeta, // <лист>.meta.json — разбирается data::parseCharacterSheet
    WindowSkinMeta, // метаданные скина окон — data::parseWindowSkin
    SoundMeta, // <звук>.meta.json (M15b) — data::parseSoundMeta, петля внутри звука AssetRef::sound
    Any // любой файл (аргумент плагина с неизвестным расширением)
};

struct AssetRef {
    std::string path; // путь от корня проекта, как в данных
    AssetKind kind = AssetKind::Any;
    std::string file; // файл данных со ссылкой (от корня проекта)
    std::string field; // путь до поля ("enemies[2].image"); пусто — файл целиком
    // Возможность, которой нужен файл (M14b, data/features.hpp): выключена — сборка «только нужные файлы» его не
    // берёт, если на него не ссылается ничто другое. Пусто — нужен всегда.
    std::string_view feature = {};
    std::string sound; // у метаданных звука (SoundMeta) — сам звук: петля проверяется по его длине
};

// Все ссылки на файлы из данных проекта (у ссылок, нужных одной возможности, — её ID: бой — враги, группы, фоны,
// музыка и звуки боя, анимации; погода — гром; частицы — картинки эффектов; параллакс — слои и команды;
// плагины — параметры и аргументы-файлы): файл проекта (шрифт, скин окон и его картинка, титул, звуки,
// лист героя, значок), система, персонажи, враги, группы, анимации, тайлсеты, карты (музыка, фон боя, слои
// параллакса, графика страниц событий), команды «Музыка», «Звук», «Параллакс» и аргументы-файлы команд плагинов в
// картах, общих событиях и боевых событиях, параметры-файлы включённых плагинов. Лист персонажа — две ссылки:
// assets/characters/<лист>.png и .meta.json. У звука с метаданными (M15b, data/sound_meta.hpp) — вторая ссылка на
// <звук>.meta.json с тем же местом: файл метаданных нужен собранной игре вместе со звуком. Пустые пути (поле не задано)
// не попадают.
// projectFileName — имя файла проекта (в ссылках из него).
[[nodiscard]] std::vector<AssetRef> collectAssetRefs(const GameData& game, const ProjectFiles& files,
                                                     std::string_view projectFileName = "game.rccfrg");

// Первые байты файла (хватает 12) — звук, который играет движок: Ogg, WAV (RIFF…WAVE), FLAC (fLaC), MP3 с тегом
// ID3 или сразу с кадра MPEG (M15a), MIDI (MThd, M15d).
[[nodiscard]] bool looksLikeAudio(std::span<const std::uint8_t> head) noexcept;

// Первые байты файла (хватает 8) — звук AAC (M15e): контейнер MP4 (.m4a, блок ftyp) или поток ADTS (.aac). Игра
// AAC не играет — редактор переводит его в Ogg Vorbis при импорте; «Проверка» говорит об этом у ссылки.
[[nodiscard]] bool looksLikeAac(std::span<const std::uint8_t> head) noexcept;

// Путь подходит для ссылки: от корня проекта, через «/», без «..», «./», «\» и диска.
[[nodiscard]] bool validAssetPath(std::string_view path) noexcept;

// Проверить ссылки по файлам на диске (корень — game.paths.root()): путь правильный, файл есть с
// точностью до регистра букв (иначе — подсказка с настоящим именем), вид по содержимому — PNG, Ogg
// Vorbis, WAV, MP3 или FLAC, TTF или OTF; метаданные листов, скина и звуков разбираются, петля звука — внутри файла
// (M15b). Одна ошибка на пару «файл данных — путь ресурса» и на поле (у листа персонажа — одна, хотя файлов два).
void checkAssetRefs(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues);

// Мелодии MIDI среди звуков (M15d): файл MIDI разбирается (иначе — ошибка); без SoundFont проекта — ошибка у каждой
// мелодии; инструментов мелодии нет в SoundFont — предупреждение (звучат ближайшие); выключенная возможность «MIDI» —
// предупреждение у каждой мелодии.
void checkMidi(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues,
               std::vector<ProjectIssue>& warnings);

// WAV среди звуков (M15e, решение 13 плана M15): кодек, которого движок не декодирует (MP3, GSM… внутри WAV; PCM не
// 8–32 бита), — ошибка у каждой ссылки; файл больше kLargeWavBytes — предупреждение: перевести в Ogg Vorbis. Файл
// читается один раз: начало (kWavHead байт — блок fmt) и размер.
inline constexpr std::size_t kWavHead = std::size_t{64} * 1024;
inline constexpr std::uint64_t kLargeWavBytes = std::uint64_t{20} * 1024 * 1024;
void checkWav(const GameData& game, const std::vector<AssetRef>& refs, std::vector<ProjectIssue>& issues,
              std::vector<ProjectIssue>& warnings);

} // namespace rccfrg::gameplay
