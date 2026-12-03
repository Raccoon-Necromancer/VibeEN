#include <rccfrg/data/autotile.hpp>
#include <rccfrg/data/tileset.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/profile_log.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tile_ops.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

const std::filesystem::path kTemplate = std::filesystem::path(RCCFRG_DEMO_DIR) / "../../editor/template";

std::string readText(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Копия шаблона нового проекта во временной папке; папка удаляется вместе с объектом.
test::TempFolder copyTemplate(const char* name) {
    test::TempFolder dir(name);
    std::filesystem::copy(kTemplate, dir, std::filesystem::copy_options::recursive);
    return dir;
}

std::vector<int> grid(std::initializer_list<int> values) {
    return values;
}

} // namespace

TEST_CASE("штамп: обрезка по краю, пустые клетки стирают или пропускаются") {
    std::vector<int> cells(9, 0);
    const TileBlock stamp{2, 2, {1, 2, data::kNoTile, 4}};
    CHECK(applyStamp({cells, 3, 3}, stamp, 2, 2) == CellRect{2, 2, 1, 1});
    CHECK(cells == grid({0, 0, 0, 0, 0, 0, 0, 0, 1}));
    CHECK(applyStamp({cells, 3, 3}, stamp, 0, 0, false) == CellRect{0, 0, 2, 2});
    CHECK(cells == grid({1, 2, 0, 0, 4, 0, 0, 0, 1}));
    CHECK(applyStamp({cells, 3, 3}, stamp, 0, 0, false).empty()); // ничего не изменилось
}

TEST_CASE("прямоугольник и заливка — штамп узором") {
    std::vector<int> cells(16, 0);
    const TileBlock checker{2, 1, {7, 8}};
    CHECK(fillRect({cells, 4, 4}, checker, CellRect::fromCorners(3, 1, 1, 1)) == CellRect{1, 1, 3, 1});
    CHECK(cells == grid({0, 0, 0, 0, 0, 7, 8, 7, 0, 0, 0, 0, 0, 0, 0, 0}));

    // Заливка: связная по сторонам область нулей.
    std::vector<int> fill = {0, 0, 5, 0, 5, 5, 0, 5, 0};
    CHECK(floodFill({fill, 3, 3}, TileBlock::single(9), 0, 0) == CellRect{0, 0, 2, 3});
    CHECK(fill == grid({9, 9, 5, 9, 5, 5, 9, 5, 0})); // нижний правый ноль не связан с областью
    // Узор, содержащий значение области, не обрывает заливку.
    std::vector<int> same(4, 1);
    floodFill({same, 2, 2}, TileBlock{2, 1, {1, 2}}, 0, 0);
    CHECK(same == grid({1, 2, 1, 2}));
}

TEST_CASE("копия блока и новый размер слоя") {
    const std::vector<int> cells = {1, 2, 3, 4, 5, 6};
    const TileBlock block = copyBlock(cells, 3, 2, {1, 1, 3, 2});
    CHECK(block.width == 3);
    CHECK(block.cells == grid({5, 6, data::kNoTile, data::kNoTile, data::kNoTile, data::kNoTile}));
    CHECK(resizeCells(cells, 3, 2, 2, 3, -1) == grid({1, 2, 4, 5, -1, -1}));
}

TEST_CASE("кисть (M7a): только тайлы и наборы автотайлов тайлсета карты") {
    data::TilesetDef tileset;
    tileset.columns = 8;
    tileset.rows = 7; // 56 тайлов, как в демо
    data::AutotileDef water;
    water.id = 1;
    water.tile = 32;
    tileset.autotiles.push_back(water);
    CHECK(stampFitsTileset(TileBlock::single(0), tileset));
    CHECK(stampFitsTileset(TileBlock{2, 1, {55, data::kNoTile}}, tileset));
    CHECK(stampFitsTileset(TileBlock::single(data::autotileCode(1)), tileset));
    CHECK(stampFitsTileset(TileBlock{}, tileset));
    // Тайл с карты с большим тайлсетом, регион 200 со слоя регионов, набора нет.
    CHECK_FALSE(stampFitsTileset(TileBlock{2, 1, {3, 400}}, tileset));
    CHECK_FALSE(stampFitsTileset(TileBlock::single(200), tileset));
    CHECK_FALSE(stampFitsTileset(TileBlock::single(56), tileset));
    CHECK_FALSE(stampFitsTileset(TileBlock::single(data::autotileCode(2)), tileset));
    CHECK_FALSE(stampFitsTileset(TileBlock::single(0), data::TilesetDef{}));
}

TEST_CASE("мазок и вставка буфера (M7a): кисть и буфер — только из тайлсета карты, регионы — не тайлы") {
    data::TilesetDef tileset;
    tileset.columns = 8;
    tileset.rows = 7; // 56 тайлов, как у тайлсета поля в демо
    data::AutotileDef water;
    water.id = 1;
    water.tile = 32;
    tileset.autotiles.push_back(water);
    // Мазок на слое тайлов — кистью, если она из тайлсета; иначе мазка нет (кисть сбрасывается).
    const TileBlock brush{2, 1, {5, data::autotileCode(1)}};
    REQUIRE(strokeStamp(brush, false, 7, tileset).has_value());
    CHECK(strokeStamp(brush, false, 7, tileset)->cells == brush.cells);
    CHECK_FALSE(strokeStamp(TileBlock::single(400), false, 7, tileset).has_value());
    CHECK_FALSE(strokeStamp(TileBlock::single(data::autotileCode(3)), false, 7, tileset).has_value());
    // На слое регионов — номер региона, какой бы ни была кисть тайлов.
    const std::optional<TileBlock> region = strokeStamp(TileBlock::single(400), true, 7, tileset);
    REQUIRE(region.has_value());
    CHECK(region->cells == std::vector<int>{7});

    // Буфер с карты с большим тайлсетом (тайл 400) — не вставляется.
    CHECK_FALSE(clipboardFitsTileLayer(TileBlock::single(400), false, tileset));
    // Регионы со слоя регионов — не вставляются, хотя номер 5 есть и среди тайлов: кисть тайлов записала
    // бы их в слой тайлов.
    CHECK(stampFitsTileset(TileBlock::single(5), tileset));
    CHECK_FALSE(clipboardFitsTileLayer(TileBlock::single(5), true, tileset));
    // Тайлы этого тайлсета — вставляются; пустой буфер — нет.
    CHECK(clipboardFitsTileLayer(TileBlock::single(5), false, tileset));
    CHECK(clipboardFitsTileLayer(brush, false, tileset));
    CHECK_FALSE(clipboardFitsTileLayer(TileBlock{}, false, tileset));
}

TEST_CASE("дерево карт: добавление, удаление, смена родителя без циклов") {
    JsonDocument index = JsonDocument::parse(R"({"format": "rccfrg.map-index", "version": 1, "maps": [
        {"id": "a", "file": "a.json"}, {"id": "b", "file": "b.json", "parent": "a"}]})");
    CHECK(uniqueMapId(index) == "map001");
    addMapEntry(index, "c", "c.json", "b");
    CHECK(mapParent(index, "c") == "b");
    CHECK_FALSE(setMapParent(index, "a", "c")); // a стала бы потомком c
    CHECK(setMapParent(index, "c", ""));
    CHECK(mapParent(index, "c").empty());
    CHECK(setMapParent(index, "c", "b"));
    CHECK(removeMapEntry(index, "b") == "b.json");
    CHECK(mapParent(index, "c") == "a"); // дочерняя карта перешла к родителю удалённой
}

TEST_CASE("документ карты: размер, слои, клетки") {
    JsonDocument map = newMapDocument("m", "Карта", 3, 2, "field", 0);
    writeMapCells(map, 1, {9, 9, 9, 9, 9, 9}, 1, 0, 1, 2);
    CHECK(mapCells(map, 1) == grid({-1, 9, -1, -1, 9, -1}));
    writeMapCells(map, kRegionsLayer, {0, 0, 3, 0, 0, 0}, 2, 0, 1, 1);
    CHECK(mapCells(map, kRegionsLayer) == grid({0, 0, 3, 0, 0, 0}));
    map["events"].push_back(JsonDocument::parse(R"({"id": 1, "x": 2, "y": 1, "pages": [{}]})"));
    CHECK(resizeMapDocument(map, 2, 2) == 1);
    CHECK(map["events"][0]["x"].get<int>() == 1);
    CHECK(mapCells(map, 0) == grid({0, 0, 0, 0}));
    CHECK(mapCells(map, kRegionsLayer) == grid({0, 0, 0, 0}));
    addMapLayer(map, uniqueLayerName(map, "decor"));
    CHECK(map["layers"][2]["name"].get<std::string>() == "decor 2");
    moveMapLayer(map, 2, -2);
    CHECK(map["layers"][0]["name"].get<std::string>() == "decor 2");
    removeMapLayer(map, 0);
    CHECK(map["layers"].size() == 2);
}

TEST_CASE("шаблон: файлы в стабильном виде, проект открывается") {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(kTemplate)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string relative = std::filesystem::relative(entry.path(), kTemplate).generic_string();
        CAPTURE(relative);
        const std::string original = readText(entry.path());
        std::string error;
        const auto document =
            data::parseJsonDocument({reinterpret_cast<const std::uint8_t*>(original.data()), original.size()}, error);
        REQUIRE(document);
        CHECK(data::writeJson(*document, data::jsonStyleForPath(relative)) == original);
    }
    const test::TempFolder dir = copyTemplate("rccfrg-editor-template-test");
    auto project = EditorProject::open((dir / "game.rccfrg").string());
    INFO(project.error);
    REQUIRE(project);
    auto map = (*project.value)->parseMap("map001");
    INFO(map.error);
    CHECK(map);
}

TEST_CASE("история: серия правок с одним ключом — один шаг (решение 8 плана M6c)") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-series-test");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    History history;
    const std::string mapPath = project.mapPath("map001");
    const auto paint = [&](int tile, const std::string& series) {
        Transaction edit(project, "Стрелка", {mapPath});
        edit.setSeries(series);
        // Клетки — весь слой (размер карты), меняется одна.
        std::vector<int> cells = mapCells(*project.document(mapPath), 1);
        cells.at(0) = tile;
        writeMapCells(*project.edit(mapPath), 1, cells, 0, 0, 1, 1);
        return edit.commit(history);
    };
    CHECK(paint(20, "nudge/1"));
    CHECK(paint(21, "nudge/1"));
    CHECK(paint(22, "nudge/1"));
    CHECK(history.size() == 1);
    // Другая серия (новый фокус кадра) — новый шаг.
    CHECK(paint(23, "nudge/2"));
    CHECK(history.size() == 2);
    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 22);
    // Отмена всей первой серии одним шагом.
    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == data::kNoTile);
    history.redo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 22);
    // После отмены серия не продолжается в отменённый шаг: последним в истории стал другой шаг.
    CHECK(paint(24, "nudge/2"));
    CHECK(history.size() == 2);
    CHECK_FALSE(history.canRedo());
}

TEST_CASE("проект: правка, отмена и повтор, сохранение и удаление файла") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-project-test");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    History history;
    const std::string mapPath = project.mapPath("map001");
    REQUIRE(mapPath == "data/maps/map001.json");
    CHECK_FALSE(project.dirty());

    // Мазок: одна правка в истории.
    Transaction stroke(project, "Карандаш", {mapPath});
    const std::uint64_t revision = project.revision(mapPath);
    JsonDocument* map = project.edit(mapPath);
    REQUIRE(map != nullptr);
    writeMapCells(*map, 1, std::vector<int>(300, 20), 0, 0, 2, 2);
    CHECK(project.revision(mapPath) > revision);
    CHECK(stroke.commit(history));
    CHECK(history.canUndo());
    CHECK(project.dirty());

    // Новая карта и запись в дерево — тоже одна правка.
    Transaction create(project, "Новая карта", {std::string(kMapIndexPath), "data/maps/map002.json"});
    JsonDocument* index = project.edit(kMapIndexPath);
    addMapEntry(*index, "map002", "map002.json", "map001");
    project.setDocument("data/maps/map002.json", newMapDocument("map002", "Вторая", 5, 5, "field", 1));
    CHECK(create.commit(history));
    CHECK(project.parseMap("map002"));

    std::string error;
    REQUIRE(project.save(error));
    CHECK(std::filesystem::exists(dir / "data/maps/map002.json"));
    CHECK_FALSE(project.dirty());

    // Отмена создания удаляет файл при следующем сохранении.
    const std::vector<std::string> touched = history.undo(project);
    CHECK(touched.size() == 2);
    CHECK(project.mapPath("map002").empty());
    REQUIRE(project.save(error));
    CHECK_FALSE(std::filesystem::exists(dir / "data/maps/map002.json"));

    history.undo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == data::kNoTile);
    history.redo(project);
    CHECK(mapCells(*project.document(mapPath), 1)[0] == 20);
    CHECK(history.redoLabel() == "Новая карта");

    // Неизменённый документ после пустой правки — шаг не добавляется.
    Transaction nothing(project, "Ничего", {mapPath});
    CHECK_FALSE(nothing.commit(history));

    // Строки: имя "str:" правится в таблице, обычный текст — прямо в данных.
    CHECK(project.setText("Карта 1", "Луг") == "Луг");
}

TEST_CASE("Профайлер плейтеста: строка ##profile разбирается, история — 30 с, медленное сложено") {
    core::ProfileSummary summary;
    summary.time = 7.0;
    summary.frames = 59;
    summary.avgFrameMs = 16.9;
    summary.maxFrameMs = 33.5;
    summary.phaseMs[static_cast<std::size_t>(core::ProfilePhase::Events)] = 1.25;
    summary.otherMs = 0.5;
    summary.counters = {.drawCalls = 40,
                        .vertices = 9000,
                        .textures = 12,
                        .textureBytes = 4096,
                        .bufferBytes = 8192,
                        .gpuMs = 2.5,
                        .entities = 15};
    summary.slow.push_back({{core::ProfileSource::Kind::MapEvent, "meadow", 5, 1, {}, {}}, 3.5, 3.5, 1});
    summary.slow.push_back(
        {{core::ProfileSource::Kind::Plugin, {}, 0, -1, "chatter", "событие frame"}, 0.75, 0.125, 59});
    const std::string line = "INFO: [player] ##profile " + core::profileSummaryJson(summary);
    REQUIRE(isProfileLine(line));
    CHECK_FALSE(isProfileLine("INFO: [player] Перезагрузка: 1 файл"));
    const std::optional<core::ProfileSummary> parsed = parseProfileLine(line);
    REQUIRE(parsed.has_value());
    CHECK(parsed->frames == 59);
    CHECK(parsed->avgFrameMs == doctest::Approx(16.9));
    CHECK(parsed->phaseMs[static_cast<std::size_t>(core::ProfilePhase::Events)] == doctest::Approx(1.25));
    CHECK(parsed->counters.vertices == 9000);
    CHECK(parsed->counters.gpuMs == doctest::Approx(2.5));
    REQUIRE(parsed->slow.size() == 2);
    CHECK(parsed->slow[0].source == summary.slow[0].source);
    CHECK(parsed->slow[1].source == summary.slow[1].source);
    CHECK(parsed->slow[1].calls == 59);
    CHECK_FALSE(parseProfileLine("##profile {не JSON").has_value());

    ProfileHistory history;
    for (int i = 0; i < 40; ++i) {
        history.add(*parsed);
    }
    CHECK(history.seconds().size() == ProfileHistory::kSeconds);
    const std::vector<core::ProfileSlow> slow = history.slowest();
    REQUIRE(slow.size() == 2);
    CHECK(slow[0].source.map == "meadow");
    CHECK(slow[0].totalMs == doctest::Approx(3.5 * 30));
    CHECK(slow[0].calls == 30);
    CHECK(slow[1].maxMs == doctest::Approx(0.125));
}

TEST_CASE("Недавние проекты (M7a): записи в одном виде пути, без повторов") {
    using List = std::vector<std::string>;
    // Записи старых настроек: тот же проект в другом виде пути и пустая строка.
    List recent = {"/games/a/./game.rccfrg", "/games/b/game.rccfrg", "", "/games/x/../a/game.rccfrg",
                   "/games/a/game.rccfrg"};
    normalizeRecentProjects(recent);
    CHECK(recent == List{"/games/a/game.rccfrg", "/games/b/game.rccfrg"});
    // Открытие проекта из старой записи — не второй строкой в списке.
    addRecentProject(recent, "/games/b/./game.rccfrg", 10);
    CHECK(recent == List{"/games/b/game.rccfrg", "/games/a/game.rccfrg"});
    removeRecentProject(recent, "/games/x/../a/game.rccfrg");
    CHECK(recent == List{"/games/b/game.rccfrg"});
    for (int i = 0; i < 12; ++i) {
        addRecentProject(recent, "/games/" + std::to_string(i) + "/game.rccfrg", 10);
    }
    CHECK(recent.size() == 10);
    CHECK(recent.front() == "/games/11/game.rccfrg");
#ifdef _WIN32
    // До M7a редактор на Windows писал пути с «\», с M7a — с «/».
    List windows = {"C:\\Games\\A\\game.rccfrg", "C:/Games/B/game.rccfrg", "C:/Games/A/game.rccfrg"};
    normalizeRecentProjects(windows);
    CHECK(windows == List{"C:/Games/A/game.rccfrg", "C:/Games/B/game.rccfrg"});
    addRecentProject(windows, "C:\\Games\\B\\game.rccfrg", 10);
    CHECK(windows == List{"C:/Games/B/game.rccfrg", "C:/Games/A/game.rccfrg"});
#endif
}

TEST_CASE("Файлы проекта (M7a): файл с ошибкой JSON читается и разбирается заново, только когда он изменился") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-failed-m7a");
    const std::string mapPath = "data/maps/map001.json";
    const std::filesystem::path mapFile = dir / mapPath;
    const std::string mapText = readText(mapFile);
    const auto writeMap = [&](const std::string& text) {
        std::ofstream file(mapFile, std::ios::binary | std::ios::trunc);
        file << text;
    };
    // Две ошибки JSON в файлах одной длины: в конце файла и в его начале (нет «:»).
    const std::string atEnd = R"({ "format": "rccfrg.map", )";
    const std::string noColon = R"({ "format" "rccfrg.map",  )";
    REQUIRE(atEnd.size() == noColon.size());
    writeMap(atEnd);
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;

    std::string first;
    CHECK(project.document(mapPath, &first) == nullptr);
    REQUIRE_FALSE(first.empty());
    // Другие байты той же длины с прежним временем изменения: по отметке файл тот же — он не читается и не
    // разбирается заново (раньше — при каждом обращении: «Свойства карты» и дерево карт делали это каждый кадр).
    // Ошибка — запомненная: по ней и видно, что файл не прочитан.
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(mapFile);
    writeMap(noColon);
    std::filesystem::last_write_time(mapFile, modified);
    std::string again;
    CHECK(project.document(mapPath, &again) == nullptr);
    CHECK(again == first);
    CHECK(project.broken(mapPath));
    const data::LoadResult<data::MapDef> parsed = project.parseMap("map001");
    REQUIRE_FALSE(parsed);
    CHECK(parsed.error == first);
    // Время изменения другое — файл читается заново.
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string changed;
    CHECK(project.document(mapPath, &changed) == nullptr);
    CHECK(changed != first);
    // «Забыть неизменённые» (файл изменили вне редактора) забывает и запомненную ошибку: следующее чтение — с диска.
    writeMap(atEnd);
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string kept;
    CHECK(project.document(mapPath, &kept) == nullptr);
    CHECK(kept == changed);
    project.forgetClean("data/maps/");
    std::string reread;
    CHECK(project.document(mapPath, &reread) == nullptr);
    CHECK(reread == first);
    // Размер другой, время изменения прежнее (запись в тот же отсчёт времени: файл обрезали, редактор прочитал
    // его, запись закончилась) — файл читается заново.
    writeMap(noColon + " ");
    std::filesystem::last_write_time(mapFile, modified + std::chrono::seconds(1));
    std::string resized;
    CHECK(project.document(mapPath, &resized) == nullptr);
    CHECK(resized != first);
    CHECK(resized == changed);
    // Исправлен — разбирается.
    writeMap(mapText);
    CHECK(project.document(mapPath) != nullptr);
    CHECK(project.parseMap("map001"));
}

TEST_CASE("Окно карты (M7a): карта с ошибкой JSON разбирается заново и пишется в консоль, только когда изменилась") {
    const test::TempFolder dir = copyTemplate("rccfrg-editor-stamp-m7a");
    const std::string mapPath = "data/maps/map001.json";
    const std::string mapText = readText(dir / mapPath);
    const auto writeMap = [&](const std::string& text) {
        std::ofstream file(dir / mapPath, std::ios::binary | std::ios::trunc);
        file << text;
    };
    writeMap(R"({ "format": "rccfrg.map", )");
    auto opened = EditorProject::open((dir / "game.rccfrg").string());
    REQUIRE(opened);
    EditorProject& project = **opened.value;

    // Окно карты разбирает карту и запоминает ключ разбора (файл, тайлсеты, проверка проекта): пока он тот же,
    // карта не разбирается заново. У карты с ошибкой JSON номер правки не растёт (0, как у «ещё не разобрана»):
    // окно, которое сверялось с ним, разбирало такую карту заново дважды за кадр.
    const data::LoadResult<data::MapDef> broken = project.parseMap("map001");
    REQUIRE_FALSE(broken);
    const MapParseKey shown = project.mapParseKey(mapPath);
    CHECK(shown.file.revision == 0);
    CHECK(project.mapParseKey(mapPath) == shown);
    CHECK(project.mapParseKey(mapPath) == shown);
    // Ошибка — в консоль при первом разборе карты; та же ошибка той же карты при разборе заново (после проверки
    // проекта) — нет: окно карты показывает её и так (раньше — строка в консоли на каждый разбор).
    CHECK(reportMapError("", "", "map001", broken.error));
    project.refresh();
    const MapParseKey checked = project.mapParseKey(mapPath);
    CHECK(checked != shown);
    const data::LoadResult<data::MapDef> again = project.parseMap("map001");
    REQUIRE_FALSE(again);
    CHECK_FALSE(reportMapError("map001", broken.error, "map001", again.error));
    CHECK(reportMapError("map002", broken.error, "map001", again.error)); // до неё показывалась другая карта
    CHECK(reportMapError("map001", "", "map001", again.error)); // прошлый разбор удался
    // Исправление вне редактора меняет ключ (по времени изменения и размеру файла на диске).
    writeMap(mapText);
    CHECK(project.mapParseKey(mapPath) != checked);
    REQUIRE(project.parseMap("map001"));
    // Документ в памяти: ключ — по номеру правки, диск больше не спрашивается; правка карты или тайлсетов меняет
    // его.
    const MapParseKey loaded = project.mapParseKey(mapPath);
    CHECK(loaded.file.revision != 0);
    CHECK_FALSE(loaded.file.modified.has_value());
    writeMap(R"({ "format": "rccfrg.map", )");
    CHECK(project.mapParseKey(mapPath) == loaded);
    REQUIRE(project.edit(mapPath) != nullptr);
    const MapParseKey edited = project.mapParseKey(mapPath);
    CHECK(edited != loaded);
    REQUIRE(project.edit("data/database/tilesets.json") != nullptr);
    CHECK(project.mapParseKey(mapPath) != edited);
}
