// Замеры правки большого проекта (решение 4 плана M7, шаг M7b). Это не тест: при обычном запуске набора
// он пропускается. tools/measure.py запускает его с проектом из tools/make_stress_project.py:
//
//   RCCFRG_MEASURE_PROJECT=build/stress rccfrg_editor_core_tests -tc="Замеры*" --no-skip
//
// и берёт из вывода строки "##time {…}" (как у редактора с --profile) и "##memory {…}" — память шагов
// истории. Проект не меняется: правки остаются в памяти, файлы не записываются.

#include <rccfrg/core/profiler.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/references.hpp>

#include <doctest/doctest.h>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

using namespace rccfrg;
using namespace rccfrg::editor;

namespace {

// Занятая память кучи (только glibc); 0 — неизвестно.
std::size_t heapBytes() {
#if defined(__GLIBC__)
    return mallinfo2().uordblks;
#else
    return 0;
#endif
}

template <typename F> void timed(const char* what, F&& f) {
    const auto start = std::chrono::steady_clock::now();
    f();
    core::logTiming(what, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
}

} // namespace

TEST_CASE("Замеры: правка большого проекта" * doctest::skip()) {
    const char* root = std::getenv("RCCFRG_MEASURE_PROJECT");
    REQUIRE_MESSAGE(root != nullptr, "нужна переменная RCCFRG_MEASURE_PROJECT — папка проекта");
    const char* mapEnv = std::getenv("RCCFRG_MEASURE_MAP");
    const std::string mapId = mapEnv != nullptr ? mapEnv : "stress";
    core::setTimingLog(true);

    data::LoadResult<std::unique_ptr<EditorProject>> opened;
    timed("project-open", [&] { opened = EditorProject::open(std::string(root) + "/game.rccfrg"); }); // и project-check
    REQUIRE(opened);
    EditorProject& project = **opened.value;
    project.refresh(); // project-check — второй раз, файлы уже в памяти
    timed("map-parse", [&] { REQUIRE(project.parseMap(mapId)); });
    const std::string path = project.mapPath(mapId);
    REQUIRE(!path.empty());
    timed("project-files", [&] { (void)project.files(); });

    // Мазки карандашом: по 10 клеток слоя земли в строке; каждый — шаг истории. Память шага — без первого мазка:
    // после него у проекта остаётся запасная копия карты (EditorProject::keepSpareCopies) — одна на проект.
    History history;
    constexpr int kStrokes = 20;
    std::size_t heapBefore = 0;
    for (int stroke = 0; stroke < kStrokes; ++stroke) {
        if (stroke == 1) {
            heapBefore = heapBytes();
        }
        Transaction edit(project, "Карандаш", {path}); // edit-begin
        JsonDocument* document = project.edit(path);
        REQUIRE(document != nullptr);
        std::vector<int> cells;
        timed("map-cells", [&] { cells = mapCells(*document, 0); });
        const int width = (*document)["width"].get<int>();
        for (int x = 0; x < 10; ++x) {
            cells[static_cast<std::size_t>(stroke) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
                (stroke + x) % 2;
        }
        timed("map-write", [&] { writeMapCells(*document, 0, cells, 0, stroke, 10, 1); });
        REQUIRE(edit.commit(history)); // edit-commit
    }
    const std::size_t heapAfter = heapBytes();
    if (heapBefore != 0) {
        std::printf("##memory {\"what\":\"history-step\",\"bytes\":%zu}\n",
                    heapAfter > heapBefore ? (heapAfter - heapBefore) / (kStrokes - 1) : std::size_t{0});
    }
    // Проверка после правки в фоне (M7b): главный поток — только снимок текстов документов (check-start).
    timed("check-start", [&] { REQUIRE(project.startCheck()); });
    while (!project.finishCheck()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    (void)project.edit(path); // проверка сразу — по новой правке
    timed("project-check-after-edit", [&] { project.refresh(); });
    for (int i = 0; i < kStrokes; ++i) {
        (void)history.undo(project); // history-undo
    }
    for (int i = 0; i < kStrokes; ++i) {
        (void)history.redo(project); // history-redo
    }

    // Поиск мест использования: персонаж 1 и переменная с ID 11 (их ставит make_stress_project.py).
    timed("find-uses-record", [&] { (void)recordUses(project, DbSection::Actors, 1); });
    timed("find-uses-name", [&] { (void)nameUses(project, NameKind::Variable, "var_11"); });
    timed("name-use-counts", [&] { (void)nameUseCounts(project, NameKind::Variable); });
    timed("string-key-uses", [&] { (void)project.stringKeyUses(); });
    core::setTimingLog(false);
}
