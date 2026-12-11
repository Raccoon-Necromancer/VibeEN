// Ресурсы проекта в редакторе (план M6e, решения 2 и 3): имя при импорте, где используется,
// переименование со ссылками и отменой, корзина, строки LICENSES.md, метаданные листов.

#include <rccfrg/core/file.hpp>
#include <rccfrg/editor/assets.hpp>
#include <rccfrg/editor/json_utils.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

// Копия демо во временной папке (переименование пишет на диск); папка удаляется вместе с объектом.
test::TempFolder copyDemo(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(std::filesystem::path(RCCFRG_DEMO_DIR), dir, std::filesystem::copy_options::recursive);
    return dir;
}

std::unique_ptr<EditorProject> openProject(const std::filesystem::path& dir) {
    auto project = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE_MESSAGE(project.ok(), project.error);
    return std::move(*project.value);
}

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string stringAt(EditorProject& project, const std::string& file, const char* pointer) {
    const JsonDocument* document = project.document(file);
    REQUIRE(document != nullptr);
    const JsonDocument* value = resolve(*document, JsonPointer(pointer));
    REQUIRE(value != nullptr);
    return value->get<std::string>();
}

} // namespace

TEST_CASE("Ресурсы: имя при импорте — латиница строчными, без пробелов") {
    CHECK(importFileName("Музыка Луга (финал).OGG") == "muzyka-luga-final.ogg");
    CHECK(importFileName("C:\\\\Загрузки\\\\Щука_и_Ёж 2.png") == "shchuka_i_yozh-2.png");
    CHECK(importFileName("hero.meta.json") == "hero.meta.json");
    CHECK(importFileName("   .png") == "file.png");
    CHECK(importFileName("Объём!!!") == "obyom");
    CHECK(importFileName("Дверь—скрип.WAV") == "dver-skrip.wav");
}

TEST_CASE("Ресурсы: список assets/, вид файла, где используется") {
    const auto dir = copyDemo("rccfrg-assets-list");
    auto project = openProject(dir);
    const std::vector<std::string> assets = listAssets(*project);
    CHECK(std::find(assets.begin(), assets.end(), "assets/enemies/slime.png") != assets.end());
    CHECK(std::find(assets.begin(), assets.end(), "assets/LICENSES.md") != assets.end());
    CHECK(assetTypeOf("assets/audio/music/meadow.ogg") == AssetType::Audio);
    CHECK(assetTypeOf("assets/fonts/Inter-Regular.TTF") == AssetType::Font);
    CHECK(assetTypeOf("assets/characters/hero.meta.json") == AssetType::Json);

    const std::vector<gameplay::AssetRef> refs = projectAssetRefs(*project);
    const std::vector<gameplay::AssetRef> slime = assetUses(refs, "assets/enemies/slime.png");
    REQUIRE_FALSE(slime.empty());
    CHECK(slime.front().file == "data/database/enemies.json");
    // Лист персонажа — по любой из двух ссылок, одно место — один раз.
    const std::vector<gameplay::AssetRef> squirrel = assetUses(refs, "assets/characters/squirrel.meta.json");
    REQUIRE(squirrel.size() == assetUses(refs, "assets/characters/squirrel.png").size());
    REQUIRE_FALSE(squirrel.empty());
    CHECK(squirrel.front().file == "data/maps/meadow.json");
}

TEST_CASE("Ресурсы: переименование листа — файлы и ссылки одним шагом, отмена и повтор") {
    const auto dir = copyDemo("rccfrg-assets-rename");
    auto project = openProject(dir);
    History history;
    const std::vector<gameplay::AssetRef> before =
        assetUses(projectAssetRefs(*project), "assets/characters/squirrel.png");
    REQUIRE_FALSE(before.empty());
    const std::string pointer = pointerFromEnginePath(before.front().field)->to_string();

    const RenameResult result = renameAsset(*project, history, "assets/characters/squirrel.png",
                                            "assets/characters/belka.png", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(result.rewritten == static_cast<int>(before.size()));
    CHECK(result.missed.empty());
    CHECK(std::filesystem::exists(dir / "assets/characters/belka.png"));
    CHECK(std::filesystem::exists(dir / "assets/characters/belka.meta.json"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/characters/squirrel.png"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/characters/squirrel.meta.json"));
    CHECK(stringAt(*project, "data/maps/meadow.json", pointer.c_str()) == "belka");
    // Данные на диске уже ссылаются на новое имя.
    CHECK(readText(dir / "data/maps/meadow.json").find("\"belka\"") != std::string::npos);
    CHECK_FALSE(project->dirty());
    CHECK(history.size() == 1);

    history.undo(*project);
    CHECK(std::filesystem::exists(dir / "assets/characters/squirrel.png"));
    CHECK(std::filesystem::exists(dir / "assets/characters/squirrel.meta.json"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/characters/belka.png"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/characters/belka.meta.json"));
    CHECK(stringAt(*project, "data/maps/meadow.json", pointer.c_str()) == "squirrel");
    CHECK(readText(dir / "data/maps/meadow.json").find("\"belka\"") == std::string::npos);

    history.redo(*project);
    CHECK(std::filesystem::exists(dir / "assets/characters/belka.png"));
    CHECK(stringAt(*project, "data/maps/meadow.json", pointer.c_str()) == "belka");
}

TEST_CASE("Ресурсы: переименование звука переписывает LICENSES.md; регистр букв; занятое имя") {
    const auto dir = copyDemo("rccfrg-assets-sound");
    auto project = openProject(dir);
    History history;
    RenameResult result = renameAsset(*project, history, "assets/audio/sounds/cursor.ogg",
                                      "assets/audio/sounds/menu-cursor.ogg", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    // game.rccfrg в корне проекта записан в папку проекта, а не в папку «project:» текущей (core::parentPath).
    std::error_code ec;
    CHECK_FALSE(std::filesystem::exists("project:", ec));
    CHECK(result.rewritten >= 1);
    CHECK(stringAt(*project, "game.rccfrg", "/sounds/cursor") == "assets/audio/sounds/menu-cursor.ogg");
    const std::string licenses = readText(dir / "assets/LICENSES.md");
    CHECK(licenses.find("`audio/sounds/menu-cursor.ogg`") != std::string::npos);
    CHECK(licenses.find("`audio/sounds/cursor.ogg`") == std::string::npos);
    history.undo(*project);
    CHECK(readText(dir / "assets/LICENSES.md").find("`audio/sounds/cursor.ogg`") != std::string::npos);
    CHECK(stringAt(*project, "game.rccfrg", "/sounds/cursor") == "assets/audio/sounds/cursor.ogg");

    // Только регистр букв.
    result = renameAsset(*project, history, "assets/audio/sounds/ok.ogg", "assets/audio/sounds/OK.ogg", "Регистр");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(std::filesystem::exists(dir / "assets/audio/sounds/OK.ogg"));
    CHECK(stringAt(*project, "game.rccfrg", "/sounds/ok") == "assets/audio/sounds/OK.ogg");
    // Имя занято, путь не в assets/.
    CHECK_FALSE(renameAsset(*project, history, "assets/audio/sounds/buy.ogg", "assets/audio/sounds/use.ogg", "x").ok);
    CHECK_FALSE(renameAsset(*project, history, "assets/audio/sounds/buy.ogg", "data/buy.ogg", "x").ok);
    CHECK_FALSE(renameAsset(*project, history, "assets/audio/sounds/buy.ogg", "assets/../buy.ogg", "x").ok);
}

TEST_CASE("Ресурсы (M15b): импорт звука с петлёй в тегах — метаданные; переименование и корзина — вместе с ними") {
    const auto dir = copyDemo("rccfrg-assets-loop-tags");
    auto project = openProject(dir);
    History history;
    std::string error;
    // Звук с LOOPSTART и LOOPLENGTH — метаданные с той же петлёй рядом с ним.
    const std::string path =
        importAsset(*project, std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-loop.ogg", "assets/audio/music", error);
    REQUIRE_MESSAGE(path == "assets/audio/music/tone-loop.ogg", error);
    REQUIRE(importLoopTags(*project, path, error));
    const std::string meta = readText(dir / "assets/audio/music/tone-loop.meta.json");
    CHECK(meta.find(R"("loop": { "start": 1000, "length": 8000 })") != std::string::npos);
    // Метаданные уже есть — не трогаются; звук без тегов — без метаданных.
    CHECK_FALSE(importLoopTags(*project, path, error));
    const std::string plain =
        importAsset(*project, std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone.flac", "assets/audio/music", error);
    REQUIRE(!plain.empty());
    CHECK_FALSE(importLoopTags(*project, plain, error));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/music/tone.meta.json"));
    CHECK(error.empty());

    // Переименование звука переносит и метаданные; отмена — обратно.
    const RenameResult result =
        renameAsset(*project, history, path, "assets/audio/music/intro-song.ogg", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    REQUIRE(project->save(error));
    CHECK(std::filesystem::exists(dir / "assets/audio/music/intro-song.ogg"));
    CHECK(std::filesystem::exists(dir / "assets/audio/music/intro-song.meta.json"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/music/tone-loop.meta.json"));
    history.undo(*project);
    REQUIRE(project->save(error));
    CHECK(std::filesystem::exists(dir / "assets/audio/music/tone-loop.meta.json"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/music/intro-song.meta.json"));

    // Неиспользуемый звук — в корзину вместе с метаданными.
    const std::vector<gameplay::AssetRef> refs = projectAssetRefs(*project);
    REQUIRE(trashAsset(*project, history, path, assetUses(refs, path), "Удалить", error));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/music/tone-loop.ogg"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/music/tone-loop.meta.json"));
    CHECK(std::filesystem::exists(dir / ".trash/assets/audio/music/tone-loop.meta.json"));
}

TEST_CASE("Ресурсы (M15e): импорт AAC — файл Ogg в проекте; «Перевести в Ogg» — ссылки, LICENSES.md, отмена") {
    const auto dir = copyDemo("rccfrg-assets-convert");
    auto project = openProject(dir);
    History history;
    std::string error;
    CHECK(isAacFile("C:/Музыка/Песня.M4A"));
    CHECK(isAacFile("song.aac"));
    CHECK_FALSE(isAacFile("song.ogg"));
    CHECK(assetTypeOf("assets/audio/music/song.m4a") == AssetType::Audio);
    CHECK(oggPathFor("assets/audio/ambience/drip.wav") == "assets/audio/ambience/drip.ogg");
    CHECK(oggPathFor("assets/audio/a.b/noext") == "assets/audio/a.b/noext.ogg");

    // Импорт: имя — от исходного файла (латиницей), расширение .ogg; такой же — тот же путь, другой — с номером.
    const std::vector<std::uint8_t> ogg = *core::readFile(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-loop.ogg");
    const std::string imported = importConvertedSound(*project, "Моя Песня.m4a", ogg, "assets/audio/music", error);
    REQUIRE_MESSAGE(imported == "assets/audio/music/moya-pesnya.ogg", error);
    CHECK(std::filesystem::file_size(dir / "assets/audio/music/moya-pesnya.ogg") == ogg.size());
    CHECK(importConvertedSound(*project, "Моя Песня.m4a", ogg, "assets/audio/music", error) == imported);
    std::vector<std::uint8_t> other = ogg;
    other.push_back(0);
    CHECK(importConvertedSound(*project, "моя песня.aac", other, "assets/audio/music", error) ==
          "assets/audio/music/moya-pesnya-2.ogg");
    // Петля — в тегах Ogg: метаданные, как у любого звука с тегами.
    REQUIRE(importLoopTags(*project, imported, error));
    CHECK(std::filesystem::exists(dir / "assets/audio/music/moya-pesnya.meta.json"));

    // «Перевести в Ogg»: WAV, на который ссылаются карта и LICENSES.md, с метаданными.
    std::filesystem::copy_file(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-ima.wav",
                               dir / "assets/audio/ambience/drip.wav");
    std::ofstream(dir / "assets/audio/ambience/drip.meta.json")
        << R"({ "format": "rccfrg.sound", "version": 1, "loop": { "start": 10, "length": 1000 } })";
    std::string licenses = readLicenses(*project);
    licenses = setLicense(licenses, "assets/audio/ambience/drip.wav",
                          {"", "Drip", "Author", "https://example.org", "CC0 1.0", ""});
    REQUIRE(writeLicenses(*project, licenses, error));
    if (JsonDocument* map = project->edit("data/maps/cellar.json")) {
        (*map)["music"] = "assets/audio/ambience/drip.wav";
    }
    REQUIRE(project->save(error));
    RenameResult result =
        convertAssetToOgg(*project, history, "assets/audio/ambience/drip.wav", ogg, "Перевести в Ogg: drip.ogg");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(result.rewritten == 1);
    CHECK(stringAt(*project, "data/maps/cellar.json", "/music") == "assets/audio/ambience/drip.ogg");
    CHECK(readText(dir / "data/maps/cellar.json").find("drip.ogg") != std::string::npos); // записано сразу
    CHECK(std::filesystem::file_size(dir / "assets/audio/ambience/drip.ogg") == ogg.size());
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/ambience/drip.wav"));
    CHECK(std::filesystem::exists(dir / ".trash/assets/audio/ambience/drip.wav"));
    CHECK(std::filesystem::exists(dir / "assets/audio/ambience/drip.meta.json")); // то же имя — остаётся
    CHECK(findLicense(readLicenses(*project), "assets/audio/ambience/drip.ogg").has_value());
    CHECK_FALSE(findLicense(readLicenses(*project), "assets/audio/ambience/drip.wav").has_value());
    // Отмена: WAV на месте, ссылка и LICENSES.md — на него, Ogg — снова в корзине.
    history.undo(*project);
    REQUIRE(project->save(error));
    CHECK(std::filesystem::file_size(dir / "assets/audio/ambience/drip.wav") ==
          std::filesystem::file_size(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-ima.wav"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/ambience/drip.ogg"));
    CHECK(stringAt(*project, "data/maps/cellar.json", "/music") == "assets/audio/ambience/drip.wav");
    CHECK(findLicense(readLicenses(*project), "assets/audio/ambience/drip.wav").has_value());
    // Повтор — снова Ogg.
    history.redo(*project);
    REQUIRE(project->save(error));
    CHECK(std::filesystem::file_size(dir / "assets/audio/ambience/drip.ogg") == ogg.size());
    CHECK(stringAt(*project, "data/maps/cellar.json", "/music") == "assets/audio/ambience/drip.ogg");
    // Файл .ogg с таким именем уже есть, не звук, не из assets/ — ошибка.
    std::filesystem::copy_file(std::string(RCCFRG_TEST_AUDIO_DATA_DIR) + "/tone-u8.wav",
                               dir / "assets/audio/ambience/drip.wav");
    CHECK_FALSE(convertAssetToOgg(*project, history, "assets/audio/ambience/drip.wav", ogg, "x").ok);
    CHECK_FALSE(convertAssetToOgg(*project, history, "assets/enemies/slime.png", ogg, "x").ok);
    CHECK_FALSE(convertAssetToOgg(*project, history, "data/maps/cellar.json", ogg, "x").ok);
}

TEST_CASE("Ресурсы: в корзину — только неиспользуемый, отмена возвращает") {
    const auto dir = copyDemo("rccfrg-assets-trash");
    auto project = openProject(dir);
    History history;
    { std::ofstream(dir / "assets/enemies/old.png") << "x"; }
    const std::vector<gameplay::AssetRef> refs = projectAssetRefs(*project);
    std::string error;
    CHECK_FALSE(trashAsset(*project, history, "assets/enemies/slime.png", assetUses(refs, "assets/enemies/slime.png"),
                           "Удалить", error));
    CHECK_FALSE(error.empty());
    REQUIRE(trashAsset(*project, history, "assets/enemies/old.png", assetUses(refs, "assets/enemies/old.png"),
                       "Удалить", error));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/enemies/old.png"));
    CHECK(std::filesystem::exists(dir / ".trash/assets/enemies/old.png"));
    const std::vector<std::string> assets = listAssets(*project);
    CHECK(std::find(assets.begin(), assets.end(), "assets/enemies/old.png") == assets.end());
    history.undo(*project);
    CHECK(std::filesystem::exists(dir / "assets/enemies/old.png"));
    CHECK_FALSE(std::filesystem::exists(dir / ".trash/assets/enemies/old.png"));
}

TEST_CASE("Ресурсы: строки LICENSES.md — найти, заменить, добавить в таблицу той же папки, убрать") {
    const std::string markdown =
        "# Ресурсы\n\n## Звук\n\n"
        "| Файл | Название | Автор | Источник | Лицензия | Что изменено |\n"
        "|---|---|---|---|---|---|\n"
        "| `audio/a.ogg` | A | Ann | https://a | CC0 1.0 | моно |\n\n"
        "## Шрифт\n\n| Файл | Название | Автор | Источник | Лицензия |\n|---|---|---|---|---|\n"
        "| `fonts/f.ttf` | F | Fo | https://f | OFL 1.1 (текст — `fonts/OFL.txt`) |\n";
    const std::optional<LicenseEntry> a = findLicense(markdown, "assets/audio/a.ogg");
    REQUIRE(a.has_value());
    CHECK(a->file == "audio/a.ogg");
    CHECK(a->title == "A");
    CHECK(a->author == "Ann");
    CHECK(a->license == "CC0 1.0");
    CHECK(a->changes == "моно");
    CHECK_FALSE(findLicense(markdown, "assets/audio/b.ogg").has_value());

    // Новый звук — в таблицу звуков, сразу после её последней строки.
    LicenseEntry b{"", "B | бис", "Bob", "https://b", "CC-BY 4.0", ""};
    const std::string added = setLicense(markdown, "assets/audio/b.ogg", b);
    CHECK(added.find("| `audio/a.ogg` | A | Ann | https://a | CC0 1.0 | моно |\n| `audio/b.ogg` | B \\| бис | Bob | "
                     "https://b | CC-BY 4.0 |  |\n") != std::string::npos);
    const std::optional<LicenseEntry> found = findLicense(added, "assets/audio/b.ogg");
    REQUIRE(found.has_value());
    CHECK(found->author == "Bob");

    // Замена строки: столбцы — по заголовку своей таблицы (у шрифтов нет «Что изменено»).
    LicenseEntry font = *findLicense(added, "assets/fonts/f.ttf");
    font.author = "Fonter";
    font.changes = "не пишется";
    const std::string replaced = setLicense(added, "assets/fonts/f.ttf", font);
    CHECK(replaced.find("| `fonts/f.ttf` | F | Fonter | https://f | OFL 1.1 (текст — `fonts/OFL.txt`) |\n") !=
          std::string::npos);

    // Убрать; переименовать.
    const std::string removed = removeLicense(replaced, "assets/audio/a.ogg");
    CHECK_FALSE(findLicense(removed, "assets/audio/a.ogg").has_value());
    CHECK(findLicense(removed, "assets/audio/b.ogg").has_value());
    const std::string renamed = renameInLicenses(removed, "assets/audio/b.ogg", "assets/audio/bis.ogg");
    CHECK(findLicense(renamed, "assets/audio/bis.ogg").has_value());

    // Пустой файл — с заголовком и разделом «Сторонние файлы».
    const std::string fresh = setLicense("", "assets/music/x.ogg", {"", "X", "Xa", "https://x", "CC0 1.0", ""});
    CHECK(fresh.starts_with("# Сторонние ресурсы"));
    CHECK(fresh.find("## Сторонние файлы") != std::string::npos);
    CHECK(findLicense(fresh, "assets/music/x.ogg")->license == "CC0 1.0");
}

TEST_CASE("Ресурсы: новые метаданные листа разбирает движок") {
    const JsonDocument meta = newCharacterMeta(192, 256);
    const auto parsed = parseCharacterMeta(meta, "test.meta.json");
    REQUIRE_MESSAGE(parsed.ok(), parsed.error);
    CHECK(parsed.value->frameWidth == 48);
    CHECK(parsed.value->frameHeight == 64);
    // Без опоры (решение 2 плана M9): кадр стоит на клетке низом по центру.
    CHECK_FALSE(meta.contains("anchor"));
    CHECK(parsed.value->anchorX == 24);
    CHECK(parsed.value->anchorY == 64);
    CHECK(parsed.value->directions.size() == 4);
    REQUIRE(parsed.value->clip("walk") != nullptr);
    CHECK(parsed.value->clip("walk")->frames.size() == 4);
    // Картинка не делится на столбцы — кадр во всю ширину, только idle.
    const auto single = parseCharacterMeta(newCharacterMeta(50, 64, 4, 1), "single.meta.json");
    REQUIRE_MESSAGE(single.ok(), single.error);
    CHECK(single.value->frameWidth == 50);
    CHECK(single.value->clip("walk") == nullptr);
    CHECK(sheetNameOf("assets/characters/hero.png") == "hero");
    CHECK(sheetNameOf("assets/characters/hero.meta.json") == "hero");
    CHECK(sheetNameOf("assets/characters/sub/hero.png").empty());
    CHECK(sheetNameOf("assets/enemies/slime.png").empty());
}

TEST_CASE("Ресурсы (M7a): регистр букв правит LICENSES.md; JSON с ошибкой переносится файлом, а не удаляется") {
    const auto dir = copyDemo("rccfrg-assets-m7a");
    auto project = openProject(dir);
    History history;
    // Строка LICENSES.md идёт source → tmp → target: раньше второй перенос искал временное имя.
    RenameResult result =
        renameAsset(*project, history, "assets/audio/sounds/ok.ogg", "assets/audio/sounds/OK.ogg", "Регистр");
    REQUIRE_MESSAGE(result.ok, result.error);
    std::string licenses = readText(dir / "assets/LICENSES.md");
    CHECK(licenses.find("`audio/sounds/OK.ogg`") != std::string::npos);
    CHECK(licenses.find(".rename.tmp") == std::string::npos);
    history.undo(*project);
    CHECK(readText(dir / "assets/LICENSES.md").find("`audio/sounds/ok.ogg`") != std::string::npos);

    // JSON-ресурс с опечаткой: документа нет, но файл есть — переименование переносит его на диске.
    {
        std::ofstream broken(dir / "assets/system/broken.json", std::ios::binary);
        broken << "{ \"format\": ";
    }
    result = renameAsset(*project, history, "assets/system/broken.json", "assets/system/fixed.json", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    std::string error;
    REQUIRE(project->saveFiles(project->dirtyFiles(), error));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/system/broken.json"));
    CHECK(readText(dir / "assets/system/fixed.json") == "{ \"format\": ");
    history.undo(*project);
    REQUIRE(project->saveFiles(project->dirtyFiles(), error));
    CHECK(readText(dir / "assets/system/broken.json") == "{ \"format\": ");
}

TEST_CASE("История (M7a): перенос не удался — шаг на месте, документы не тронуты; отмена транзакции") {
    const auto dir = copyDemo("rccfrg-history-m7a");
    auto project = openProject(dir);
    History history;
    RenameResult result = renameAsset(*project, history, "assets/audio/sounds/cursor.ogg",
                                      "assets/audio/sounds/menu-cursor.ogg", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    // Новый файл на старом месте (импорт — не шаг истории): отменить переименование нельзя.
    std::filesystem::copy_file(dir / "assets/audio/sounds/use.ogg", dir / "assets/audio/sounds/cursor.ogg");
    history.undo(*project);
    CHECK_FALSE(history.lastError().empty());
    CHECK(history.canUndo());
    CHECK(stringAt(*project, "game.rccfrg", "/sounds/cursor") == "assets/audio/sounds/menu-cursor.ogg");
    CHECK(std::filesystem::exists(dir / "assets/audio/sounds/menu-cursor.ogg"));

    // Отменённая транзакция возвращает и сделанные переносы файлов.
    Transaction edit(*project, "Перенос", {});
    FileMove move{"assets/audio/sounds/use.ogg", "assets/audio/sounds/use-2.ogg", true};
    std::string error;
    REQUIRE(moveProjectFile(*project, move, error));
    edit.addMove(move);
    edit.cancel();
    CHECK(std::filesystem::exists(dir / "assets/audio/sounds/use.ogg"));
    CHECK_FALSE(std::filesystem::exists(dir / "assets/audio/sounds/use-2.ogg"));
}

TEST_CASE("LICENSES.md (M7a): таблица — только заголовок в конце файла") {
    LicenseEntry entry;
    entry.file = "audio/a.ogg";
    entry.license = "CC0";
    const std::string text = setLicense("# Сторонние\n\n| Файл | Лицензия |", "assets/audio/a.ogg", entry);
    CHECK(text.find("| Файл | Лицензия |\n|---|---|\n| `audio/a.ogg` | CC0 |") != std::string::npos);
    CHECK(findLicense(text, "assets/audio/a.ogg").has_value());
}

TEST_CASE("История (M7a): правка JSON в памяти идёт за переносом файла — отмена переименования её не отрывает") {
    const auto dir = copyDemo("rccfrg-history-moved-m7a");
    auto project = openProject(dir);
    History history;
    const std::string broken = "assets/system/broken.json";
    const std::string fixed = "assets/system/fixed.json";
    {
        std::ofstream file(dir / broken, std::ios::binary);
        file << "{ \"format\": ";
    }
    const RenameResult result = renameAsset(*project, history, broken, fixed, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    // Исправление под новым именем, ещё не сохранённое (документ вместо файла с ошибкой).
    project->setDocument(fixed, JsonDocument::parse(R"({ "format": "ok" })"));

    // Отмена переносит файл обратно — и несохранённое исправление вместе с ним (раньше оно оставалось
    // под новым именем, и сохранение создавало второй файл, а под старым — файл с ошибкой).
    history.undo(*project);
    REQUIRE(history.lastError().empty());
    CHECK(project->document(fixed) == nullptr);
    const JsonDocument* document = project->document(broken);
    REQUIRE(document != nullptr);
    CHECK(document->at("format") == "ok");
    std::string error;
    REQUIRE(project->save(error));
    CHECK_FALSE(std::filesystem::exists(dir / fixed));
    CHECK(readText(dir / broken).find("\"ok\"") != std::string::npos);

    // Повтор и отмена после сохранения: под именем, где файла уже нет, документа в памяти не остаётся,
    // а под именем, куда файл вернулся, не остаётся «файла нет».
    history.redo(*project);
    REQUIRE(history.lastError().empty());
    REQUIRE(project->document(fixed) != nullptr);
    CHECK(project->document(broken) == nullptr);
    history.undo(*project);
    REQUIRE(history.lastError().empty());
    CHECK(project->document(fixed) == nullptr);
    CHECK(project->document(broken) != nullptr);
    const std::vector<std::string> files = project->jsonFiles();
    CHECK(std::find(files.begin(), files.end(), fixed) == files.end());
    CHECK(std::find(files.begin(), files.end(), broken) != files.end());
}

TEST_CASE("История (M7a): корзина и отмена — «файла нет» в памяти не прячет вернувшийся файл") {
    const auto dir = copyDemo("rccfrg-history-trash-m7a");
    auto project = openProject(dir);
    History history;
    const std::string path = "assets/system/old.json";
    {
        std::ofstream file(dir / path, std::ios::binary);
        file << R"({ "format": "old" })";
    }
    REQUIRE(project->document(path) != nullptr);
    std::string error;
    REQUIRE(trashAsset(*project, history, path, {}, "Удалить", error));
    CHECK(project->document(path) == nullptr);
    history.undo(*project);
    REQUIRE(history.lastError().empty());
    REQUIRE(std::filesystem::exists(dir / path));
    const JsonDocument* document = project->document(path);
    REQUIRE(document != nullptr);
    CHECK(document->at("format") == "old");
    const std::vector<std::string> files = project->jsonFiles();
    CHECK(std::find(files.begin(), files.end(), path) != files.end());

    // Место занято несохранённым документом (файла на диске ещё нет) — перенос его не затирает.
    const std::string created = "assets/system/created.json";
    project->setDocument(created, JsonDocument::parse(R"({ "format": "created" })"));
    CHECK_FALSE(moveProjectFile(*project, {path, created, false}, error));
    CHECK(std::filesystem::exists(dir / path));
    REQUIRE(project->document(created) != nullptr);
    CHECK(project->document(created)->at("format") == "created");
}

TEST_CASE("Ресурсы (M7a): JSON, удалённый в памяти, — не «JSON с ошибкой»: переименование не переносит его на диске") {
    const auto dir = copyDemo("rccfrg-assets-pending-m7a");
    auto project = openProject(dir);
    History history;
    const std::string second = "assets/system/second.json";
    const std::string third = "assets/system/third.json";
    // Создать (как «Создать метаданные» листа), сохранить и отменить без сохранения: second.json в
    // редакторе удалён, а на диске ещё есть.
    std::string error;
    Transaction create(*project, "Создать", {second});
    REQUIRE(project->createDocument(second, JsonDocument::parse(R"({ "format": "second" })"), error));
    REQUIRE(create.commit(history));
    REQUIRE(project->save(error));
    history.undo(*project);
    REQUIRE(std::filesystem::exists(dir / second));
    REQUIRE(project->document(second) == nullptr);
    CHECK_FALSE(project->broken(second));

    // Переименование идёт по документам, как у любого JSON: файла нет ни под каким именем — ни в
    // редакторе, ни на диске (раньше файл переносился на диске и появлялся под новым именем).
    const RenameResult result = renameAsset(*project, history, second, third, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(project->document(third) == nullptr);
    CHECK_FALSE(std::filesystem::exists(dir / third));
    REQUIRE(project->save(error));
    CHECK_FALSE(std::filesystem::exists(dir / second));
    CHECK_FALSE(std::filesystem::exists(dir / third));
}

TEST_CASE("Метаданные листа (M7a): «Создать метаданные» не затирает .meta.json с ошибкой JSON") {
    const auto dir = copyDemo("rccfrg-sheet-broken-m7a");
    const std::string metaPath = sheetMetaPath("hero");
    // Запятая в конце — правка вручную.
    std::string metaText = readText(dir / metaPath);
    metaText.insert(metaText.rfind('}'), ",");
    {
        std::ofstream file(dir / metaPath, std::ios::binary | std::ios::trunc);
        file << metaText;
    }
    auto project = openProject(dir);
    REQUIRE(project->broken(metaPath));
    CHECK(project->document(metaPath) == nullptr);
    // Раньше форма принимала такой файл за «метаданных нет», и «Создать» заменяло его при сохранении (а
    // отмена — удаляла).
    History history;
    std::string error;
    Transaction edit(*project, "Метаданные листа", {metaPath});
    CHECK_FALSE(project->createDocument(metaPath, newCharacterMeta(192, 256), error));
    CHECK(error.find(metaPath) != std::string::npos);
    CHECK_FALSE(edit.commit(history));
    REQUIRE(project->save(error));
    CHECK(readText(dir / metaPath) == metaText);
    // Листа без метаданных — создаются.
    const std::string freshPath = sheetMetaPath("nobody");
    CHECK_FALSE(project->exists(freshPath));
    Transaction create(*project, "Метаданные листа", {freshPath});
    CHECK(project->createDocument(freshPath, newCharacterMeta(192, 256), error));
    CHECK(create.commit(history));
    REQUIRE(project->save(error));
    CHECK(std::filesystem::exists(dir / freshPath));
}

TEST_CASE("Список выбора файла (M7a): ссылка (symlink) — под своим путём в папке, без «..»") {
    const auto dir = copyDemo("rccfrg-folder-files-m7a");
    const test::TempFolder shared("rccfrg-folder-files-shared-m7a");
    std::filesystem::create_directories(shared);
    const std::filesystem::path folder = dir / "assets" / "linked";
    std::filesystem::create_directories(folder / "sub");
    for (const std::filesystem::path& file :
         {folder / "own.png", folder / "sub" / "deep.PNG", folder / "notes.txt", shared / "hero.png"}) {
        std::ofstream(file, std::ios::binary) << "png";
    }
    // Ссылки: на файл вне проекта (общая папка с графикой) и на файл той же папки. Windows без прав на
    // ссылки — только обычные файлы.
    std::error_code ec;
    std::filesystem::create_symlink(shared / "hero.png", folder / "hero.png", ec);
    const bool links = !ec;
    if (links) {
        std::filesystem::create_symlink("own.png", folder / "alias.png", ec);
        REQUIRE_FALSE(ec);
    }
    auto project = openProject(dir);
    const std::string_view png[] = {".png"};

    std::vector<std::string> expected = {"assets/linked/own.png"};
    if (links) {
        // Раньше путь брался с раскрытием ссылок: "assets/linked/../../../…/hero.png" (проверка проекта и
        // сборка его отвергают), а alias.png показывался вторым own.png.
        expected = {"assets/linked/alias.png", "assets/linked/hero.png", "assets/linked/own.png"};
    }
    CHECK(listFolderFiles(*project, "assets/linked", png, false) == expected);
    expected.insert(expected.end(), "assets/linked/sub/deep.PNG");
    CHECK(listFolderFiles(*project, "assets/linked", png, true) == expected);
    for (const std::string& file : listFolderFiles(*project, "assets", png, true)) {
        CHECK_MESSAGE(validAssetFilePath(file), file);
    }
}

TEST_CASE("Файлы JSON проекта (M7a): ссылка (symlink) на файл вне проекта — под своим путём") {
    const auto dir = copyDemo("rccfrg-json-files-link-m7a");
    const test::TempFolder shared("rccfrg-json-files-shared-m7a");
    std::filesystem::create_directories(shared);
    std::ofstream(shared / "extra.json", std::ios::binary) << "{}";
    std::filesystem::create_directories(dir / "data" / "extra");
    std::error_code ec;
    std::filesystem::create_symlink(shared / "extra.json", dir / "data" / "extra" / "linked.json", ec);
    if (ec) {
        MESSAGE("ссылки не создаются (Windows без прав): " << ec.message());
    } else {
        auto project = openProject(dir);
        // Раньше путь брался с раскрытием ссылок ("../…/extra.json") и файл выпадал из списка: поиск ссылок
        // данных и запись всех файлов его не видели.
        const std::vector<std::string> files = project->jsonFiles();
        CHECK(std::find(files.begin(), files.end(), "data/extra/linked.json") != files.end());
        CHECK(std::find(files.begin(), files.end(), "data/maps/meadow.json") != files.end());
    }
}

namespace {

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << text;
}

} // namespace

TEST_CASE("История (M7a): отмена переноса JSON с ошибкой после его переименования документом — без ошибки") {
    const auto dir = copyDemo("rccfrg-history-rename-twice-m7a");
    auto project = openProject(dir);
    History history;
    const std::string first = "assets/system/first.json";
    const std::string second = "assets/system/second.json";
    const std::string third = "assets/system/third.json";
    writeText(dir / first, "{ \"format\": ");
    RenameResult result = renameAsset(*project, history, first, second, "Переименовать файлом");
    REQUIRE_MESSAGE(result.ok, result.error);
    // Исправлено вне редактора: следующее переименование идёт документом (и сразу пишется на диск).
    const std::string fixedText = R"({ "format": "ok" })";
    writeText(dir / second, fixedText);
    result = renameAsset(*project, history, second, third, "Переименовать документом");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK_FALSE(std::filesystem::exists(dir / second));
    CHECK(std::filesystem::exists(dir / third));

    // Отмена переименования документом — тоже сразу на диске, как само переименование: отмена переноса
    // находит файл и переносит его обратно. Раньше second.json возвращался только в память, отмена переноса
    // отвечала «second.json: файла нет — перенести в first.json нельзя», и шаг застревал в истории.
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(std::filesystem::exists(dir / second));
    CHECK_FALSE(std::filesystem::exists(dir / third));
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK_FALSE(history.canUndo());
    CHECK(readText(dir / first).find("\"ok\"") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(dir / second));
    CHECK_FALSE(std::filesystem::exists(dir / third));
    CHECK_FALSE(project->dirty());
    REQUIRE(project->document(first) != nullptr);

    // Повтор — так же.
    history.redo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(std::filesystem::exists(dir / second));
    history.redo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK_FALSE(std::filesystem::exists(dir / second));
    CHECK(readText(dir / third).find("\"ok\"") != std::string::npos);
    CHECK_FALSE(project->dirty());
}

TEST_CASE("История (M7a): отмена переноса файла, который есть только в памяти, переносит его в памяти") {
    const auto dir = copyDemo("rccfrg-history-memory-move-m7a");
    auto project = openProject(dir);
    History history;
    const std::string first = "assets/system/first.json";
    const std::string second = "assets/system/second.json";
    const std::string brokenText = "{ \"format\": ";
    writeText(dir / first, brokenText);
    const RenameResult result = renameAsset(*project, history, first, second, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    // Исправить и удалить (шагами), сохранить — second.json на диске больше нет.
    Transaction fix(*project, "Исправить", {second});
    project->setDocument(second, JsonDocument::parse(R"({ "format": "ok" })"));
    REQUIRE(fix.commit(history));
    Transaction remove(*project, "Удалить", {second});
    project->setDocument(second, std::nullopt);
    REQUIRE(remove.commit(history));
    std::string error;
    REQUIRE(project->save(error));
    REQUIRE_FALSE(std::filesystem::exists(dir / second));
    // Отмена удаления и исправления: файл с ошибкой — только в памяти, его байты ждут сохранения.
    history.undo(*project);
    history.undo(*project);
    REQUIRE(project->broken(second));
    REQUIRE_FALSE(std::filesystem::exists(dir / second));

    // Отмена переименования переносит его в памяти (раньше — «файла нет», и шаг застревал в истории).
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(project->broken(first));
    CHECK_FALSE(project->exists(second));
    history.redo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(project->broken(second));
    CHECK_FALSE(project->exists(first));
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    REQUIRE(project->save(error));
    CHECK(readText(dir / first) == brokenText);
    CHECK_FALSE(std::filesystem::exists(dir / second));
}

TEST_CASE("Ресурсы (M7a): метаданные, добавленные после запомненного «файла нет», идут за листом") {
    const auto dir = copyDemo("rccfrg-assets-stale-meta-m7a");
    auto project = openProject(dir);
    History history;
    std::filesystem::copy_file(dir / "assets/characters/hero.png", dir / "assets/characters/nometa.png");
    const std::string metaPath = sheetMetaPath("nometa");
    // Форма листа без метаданных спрашивает их документ каждый кадр: в памяти запомнено «файла нет».
    REQUIRE(project->document(metaPath) == nullptr);
    // «Добавить файл» кладёт метаданные на диск, память не трогает.
    const test::TempFolder outside("rccfrg-stale-meta-import");
    std::filesystem::create_directories(outside);
    std::filesystem::copy_file(dir / "assets/characters/hero.meta.json", outside / "nometa.meta.json");
    std::string error;
    REQUIRE(importAsset(*project, (outside / "nometa.meta.json").string(), "assets/characters", error) == metaPath);
    CHECK_FALSE(project->broken(metaPath));

    // Раньше «файла нет» в памяти уводило метаданные в путь документа: снимок — «файла нет», на диске ничего
    // не менялось, и лист оставался без метаданных, а nometa.meta.json — сиротой.
    const RenameResult result =
        renameAsset(*project, history, "assets/characters/nometa.png", "assets/characters/knight.png", "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    REQUIRE(project->save(error));
    CHECK(std::filesystem::exists(dir / sheetMetaPath("knight")));
    CHECK_FALSE(std::filesystem::exists(dir / metaPath));
    CHECK(project->document(sheetMetaPath("knight")) != nullptr);
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    REQUIRE(project->save(error));
    CHECK(std::filesystem::exists(dir / metaPath));
    CHECK_FALSE(std::filesystem::exists(dir / sheetMetaPath("knight")));
}

TEST_CASE("Окно «JSON файла» (M7a): перенос файла с ошибкой JSON меняет номер правки обоих путей") {
    const auto dir = copyDemo("rccfrg-json-window-move-m7a");
    auto project = openProject(dir);
    History history;
    const std::string first = "assets/system/first.json";
    const std::string second = "assets/system/second.json";
    const std::string brokenText = "{ \"format\": ";
    writeText(dir / first, brokenText);
    // Окно открыто на файле с ошибкой: документа в памяти нет, номер правки — как у пути без файла.
    const std::uint64_t firstOpened = project->revision(first);
    const std::uint64_t secondOpened = project->revision(second);
    const RenameResult result = renameAsset(*project, history, first, second, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    // Раньше номера не менялись (0 до и после): окно не видело, что файл ушёл, и «Применить» создавало
    // новый файл под этим именем, а файл с ошибкой оставался под другим.
    CHECK(project->revision(first) != firstOpened);
    const std::uint64_t secondRenamed = project->revision(second);
    CHECK(secondRenamed != secondOpened);
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(project->revision(second) != secondRenamed);
    const std::uint64_t secondUndone = project->revision(second);
    history.redo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK(project->revision(second) != secondUndone);
}

TEST_CASE("Ресурсы (M7a): переименование на имя файла, удалённого вне редактора, — отмена его не возвращает") {
    const auto dir = copyDemo("rccfrg-assets-stale-target-m7a");
    auto project = openProject(dir);
    History history;
    const std::string source = "assets/system/source.json";
    const std::string target = "assets/system/target.json";
    const std::string sourceText = R"({ "format": "source" })";
    writeText(dir / target, R"({ "format": "target" })");
    // Документ цели запомнен неизменённым (его читали — превью, форма), потом файл удалили вне редактора.
    REQUIRE(project->document(target) != nullptr);
    std::filesystem::remove(dir / target);
    writeText(dir / source, sourceText);

    const RenameResult result = renameAsset(*project, history, source, target, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(readText(dir / target).find("\"source\"") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(dir / source));
    // Раньше «до» шага у цели было запомненное содержимое удалённого файла: отмена (она сразу пишет на
    // диск) возвращала его под этим именем.
    history.undo(*project);
    REQUIRE_MESSAGE(history.lastError().empty(), history.lastError());
    CHECK_FALSE(std::filesystem::exists(dir / target));
    CHECK(project->document(target) == nullptr);
    CHECK(readText(dir / source).find("\"source\"") != std::string::npos);
    std::string error;
    REQUIRE(project->save(error));
    CHECK_FALSE(std::filesystem::exists(dir / target));
}

TEST_CASE("Ресурсы (M7a): переименование на имя с несохранённым содержимым в памяти — «такой файл уже есть»") {
    const auto dir = copyDemo("rccfrg-assets-unsaved-target-m7a");
    auto project = openProject(dir);
    History history;
    const std::string source = "assets/system/source.json";
    const std::string target = "assets/system/target.json";
    const std::string sourceText = R"({ "format": "source" })";
    writeText(dir / source, sourceText);
    std::string error;
    // Несохранённый документ цели (как от «Создать метаданные»): на диске файла нет.
    REQUIRE(project->createDocument(target, JsonDocument::parse(R"({ "format": "created" })"), error));
    REQUIRE_FALSE(std::filesystem::exists(dir / target));

    // Раньше занятость цели проверялась только на диске: переименование удавалось и затирало созданный документ.
    RenameResult result = renameAsset(*project, history, source, target, "Переименовать");
    CHECK_FALSE(result.ok);
    CHECK(result.error == target + ": такой файл уже есть");
    CHECK(stringAt(*project, target, "/format") == "created");
    CHECK(readText(dir / source) == sourceText);
    CHECK_FALSE(std::filesystem::exists(dir / target));
    CHECK_FALSE(history.canUndo());

    // Несохранённые байты с ошибкой JSON (их вернула отмена) — тоже.
    const std::string brokenText = "{ \"format\": ";
    project->restoreBytes(target, brokenText);
    result = renameAsset(*project, history, source, target, "Переименовать");
    CHECK_FALSE(result.ok);
    CHECK(result.error == target + ": такой файл уже есть");
    CHECK(project->brokenBytes(target) == brokenText);
    CHECK(readText(dir / source) == sourceText);
    CHECK_FALSE(history.canUndo());

    // Удаление в памяти файла, которого нет на диске, места не занимает.
    project->setDocument(target, std::nullopt);
    result = renameAsset(*project, history, source, target, "Переименовать");
    REQUIRE_MESSAGE(result.ok, result.error);
    CHECK(readText(dir / target).find("\"source\"") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(dir / source));
}
