#pragma once

// Ресурсы проекта в редакторе (решения 2 и 3 плана M6e): файлы папки assets/, где используется файл
// (ссылки данных — gameplay/asset_refs.hpp), имя файла при импорте, переименование с переписыванием
// ссылок одним шагом истории, удаление неиспользуемого в скрытую папку .trash/, строки лицензий
// assets/LICENSES.md, метаданные листов персонажей (<лист>.meta.json).

#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/gameplay/asset_refs.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

inline constexpr std::string_view kAssetsDir = "assets/";
inline constexpr std::string_view kLicensesPath = "assets/LICENSES.md";
inline constexpr std::string_view kTrashDir = ".trash/";
inline constexpr std::string_view kCharactersDir = "assets/characters/";

// Audio — и мелодии MIDI (.mid, .midi), SoundFont — .sf2 (M15d), и AAC (.m4a, .aac — игра его не играет, M15e).
enum class AssetType : std::uint8_t { Image, Audio, Font, Json, Text, SoundFont, Other };
// Вид файла по расширению (без учёта регистра).
[[nodiscard]] AssetType assetTypeOf(std::string_view path) noexcept;

// Файлы папки assets/ проекта — пути от корня через «/», по алфавиту; без скрытых (имя с точки) и *.bak, *.tmp.
[[nodiscard]] std::vector<std::string> listAssets(const EditorProject& project);
// Файлы папки folder проекта (от корня: "assets/pictures") с расширением из extensions (строчными, с точкой:
// ".png"; регистр букв в имени не важен) — список выбора файла в полях данных: пути от корня через «/», по
// алфавиту; recursive — и из вложенных папок. Ссылка (symlink) на файл — под своим путём в папке.
[[nodiscard]] std::vector<std::string> listFolderFiles(const EditorProject& project, const std::string& folder,
                                                       std::span<const std::string_view> extensions, bool recursive);

// Ссылки данных проекта на файлы (документы — с несохранёнными правками, данные — последней проверки).
[[nodiscard]] std::vector<gameplay::AssetRef> projectAssetRefs(EditorProject& project);
// Ссылки на файл path среди refs. Лист персонажа — по любой из двух ссылок (png и .meta.json).
[[nodiscard]] std::vector<gameplay::AssetRef> assetUses(const std::vector<gameplay::AssetRef>& refs,
                                                        std::string_view path);

// --- импорт
// Имя файла при импорте: строчные латинские буквы, цифры, «-», «_» и «.»; кириллица — латиницей
// (ж → zh, щ → shch, ё → yo …), пробелы и прочие знаки — «-» (повторы схлопываются, по краям — нет).
// Расширение — строчными. Пустое имя — "file".
[[nodiscard]] std::string importFileName(std::string_view name);
// Скопировать файл source (путь на диске, UTF-8) в папку folder проекта (от корня, "assets/audio/sounds")
// под именем importFileName. Такой же файл там уже есть — его путь; другой с тем же именем — имя с номером
// ("-2"). Путь от корня; пусто — ошибка (текст в error).
[[nodiscard]] std::string importAsset(const EditorProject& project, const std::string& source,
                                      const std::string& folder, std::string& error);

// Звук AAC (.m4a, .aac; M15e): игра его не играет — редактор при импорте переводит его в Ogg Vorbis (transcode).
[[nodiscard]] bool isAacFile(std::string_view path) noexcept;
// Записать звук, переведённый в Ogg (импорт AAC, M15e), в папку folder проекта: имя — importFileName(sourceName) с
// расширением .ogg; такой же файл уже есть — его путь, другой с тем же именем — имя с номером. Исходный файл в проект
// не копируется. Путь от корня; пусто — ошибка (error).
[[nodiscard]] std::string importConvertedSound(const EditorProject& project, std::string_view sourceName,
                                               std::span<const std::uint8_t> ogg, const std::string& folder,
                                               std::string& error);

// Звук с петлёй в тегах файла (LOOPSTART и LOOPLENGTH, блок smpl — audio::readLoopTags) получает при импорте
// метаданные с этой петлёй (M15b, data/sound_meta.hpp) — сразу на диске, рядом со звуком, как и сам файл. Метаданные
// уже есть или тегов нет — ничего (false). Ошибка записи — false и error.
bool importLoopTags(const EditorProject& project, const std::string& path, std::string& error);

// --- переименование и удаление
// Путь подходит для файла ресурса: в assets/, от корня, через «/», без «..» и пустых частей.
[[nodiscard]] bool validAssetFilePath(std::string_view path) noexcept;

struct RenameResult {
    bool ok = false;
    std::string error;
    int rewritten = 0; // ссылок переписано
    std::vector<gameplay::AssetRef> missed; // ссылки, которые переписать не вышло (значение по умолчанию плагина)
};
// Переименовать (переместить) файл ресурса from → to (пути от корня) одним шагом истории label: ссылки
// данных переписываются (лист персонажа — по имени листа, вместе с .meta.json; звук — вместе с метаданными, M15b),
// путь в LICENSES.md — тоже;
// файл переносится на диске сразу, затронутые документы сразу записываются (иначе данные на диске
// ссылались бы на файл, которого уже нет). Отмена (Ctrl+Z) возвращает и файл, и ссылки. Так же
// исправляется регистр букв в имени (from и to отличаются только регистром).
[[nodiscard]] RenameResult renameAsset(EditorProject& project, History& history, const std::string& from,
                                       const std::string& to, const std::string& label);

// «Перевести в Ogg» (M15e): звук path (WAV, FLAC… в assets/) заменяется файлом Ogg Vorbis ogg с тем же именем и
// расширением .ogg (oggPathFor) одним шагом истории label: ссылки данных переписываются, строка LICENSES.md — тоже,
// метаданные звука (<звук>.meta.json — то же имя) остаются, исходный файл уходит в .trash/. Файлы переносятся на диске
// сразу, документы сразу записываются; отмена возвращает исходный файл и ссылки. Файл .ogg с таким именем уже есть —
// ошибка.
[[nodiscard]] std::string oggPathFor(std::string_view path);
[[nodiscard]] RenameResult convertAssetToOgg(EditorProject& project, History& history, const std::string& path,
                                             std::span<const std::uint8_t> ogg, const std::string& label);

// Удалить файл в .trash/ проекта (тот же путь внутри) одним шагом истории — только неиспользуемый:
// uses — его ссылки (assetUses); есть — false и error. Лист персонажа — вместе с .meta.json, звук — с метаданными.
[[nodiscard]] bool trashAsset(EditorProject& project, History& history, const std::string& path,
                              const std::vector<gameplay::AssetRef>& uses, const std::string& label,
                              std::string& error);

// --- лицензии (assets/LICENSES.md: таблицы Markdown, путь в первом столбце в `обратных кавычках`, от
// папки assets/ или от корня проекта; столбцы — по заголовку таблицы)
struct LicenseEntry {
    std::string file; // путь в таблице, как написан (обычно от assets/)
    std::string title; // «Название»
    std::string author; // «Автор»
    std::string source; // «Источник»
    std::string license; // «Лицензия»
    std::string changes; // «Что изменено»
};
// Строка файла path (от корня проекта); nullopt — файла в таблицах нет (работа автора игры).
[[nodiscard]] std::optional<LicenseEntry> findLicense(std::string_view markdown, std::string_view path);
// Записать строку файла path: заменить его строку или добавить в таблицу, где уже есть файлы той же
// папки (иначе — в последнюю таблицу со столбцом «Лицензия», иначе — новым разделом «Сторонние файлы»).
// Пустой markdown — новый файл с заголовком.
[[nodiscard]] std::string setLicense(std::string_view markdown, std::string_view path, LicenseEntry entry);
// Убрать строку файла path (файл — снова работа автора игры).
[[nodiscard]] std::string removeLicense(std::string_view markdown, std::string_view path);
// Путь from → to (от корня проекта) в строках таблиц.
[[nodiscard]] std::string renameInLicenses(std::string_view markdown, std::string_view from, std::string_view to);
// Прочитать и записать assets/LICENSES.md проекта (на диске, вне истории правок).
[[nodiscard]] std::string readLicenses(const EditorProject& project);
bool writeLicenses(const EditorProject& project, std::string_view markdown, std::string& error);

// --- метаданные листов персонажей (решение 3 плана M6e)
// Имя листа по пути картинки или метаданных ("assets/characters/hero.png" → "hero"); пусто — не лист.
[[nodiscard]] std::string sheetNameOf(std::string_view path);
// Путь метаданных листа ("hero" → "assets/characters/hero.meta.json").
[[nodiscard]] std::string sheetMetaPath(std::string_view sheet);
// Порядок ключей метаданных и клипа (setOrdered).
[[nodiscard]] std::span<const std::string_view> characterMetaOrder();
[[nodiscard]] std::span<const std::string_view> characterClipOrder();
// Новые метаданные для листа imageWidth × imageHeight: columns столбцов кадров и rows строк направлений
// (down, left, right, up — сколько строк), опора — середина нижнего края кадра (на 4 точки выше), клипы
// idle (кадр 0) и walk (все столбцы, 8 шагов на кадр, по кругу).
[[nodiscard]] JsonDocument newCharacterMeta(int imageWidth, int imageHeight, int columns = 4, int rows = 4);
// Разобрать метаданные разборщиком движка (как в игре). Ошибка — в тексте результата.
[[nodiscard]] data::LoadResult<data::CharacterSheetDef> parseCharacterMeta(const JsonDocument& meta,
                                                                           std::string_view source);

} // namespace rccfrg::editor
