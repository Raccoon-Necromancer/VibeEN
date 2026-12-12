// Окно карты: карта рисуется тем же рендером и той же графикой тайлов, что в игре (колбэк списка
// команд ImGui), поверх — сетка, регионы, проходимость, события, выделение и рамка безопасной
// области. Инструменты: карандаш, прямоугольник, заливка, пипетка, выделение с переносом.

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/profiler.hpp>
#include <rccfrg/editor/map_documents.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/viewport.hpp>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace rccfrg::editor {

namespace {

constexpr std::array<float, 9> kZoomLevels = {0.25f, 0.375f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f};

struct AspectPreview {
    const char* label;
    int width;
    int height;
};
// Предпросмотр других пропорций экрана (ADR-0002): видимая область — как у плеера на таком экране.
constexpr std::array<AspectPreview, 4> kAspects = {
    {{"16:9", 1920, 1080}, {"16:10", 1920, 1200}, {"20:9", 2400, 1080}, {"4:3", 1600, 1200}}};

ImU32 regionColor(int region, int alpha) {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    ImGui::ColorConvertHSVtoRGB(std::fmod(static_cast<float>(region) * 0.618034f, 1.0f), 0.65f, 0.95f, r, g, b);
    return IM_COL32(static_cast<int>(r * 255.0f), static_cast<int>(g * 255.0f), static_cast<int>(b * 255.0f), alpha);
}

// Клетки отрезка от a до b (Брезенхем): мазок без пропусков при быстром движении мыши.
std::vector<std::pair<int, int>> lineCells(std::pair<int, int> a, std::pair<int, int> b) {
    std::vector<std::pair<int, int>> cells;
    int x = a.first;
    int y = a.second;
    const int dx = std::abs(b.first - x);
    const int dy = -std::abs(b.second - y);
    const int sx = x < b.first ? 1 : -1;
    const int sy = y < b.second ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        cells.emplace_back(x, y);
        if (x == b.first && y == b.second) {
            break;
        }
        const int e2 = 2 * error;
        if (e2 >= dy) {
            error += dy;
            x += sx;
        }
        if (e2 <= dx) {
            error += dx;
            y += sy;
        }
    }
    return cells;
}

render::RectF toRect(const anim::FrameRect& rect) {
    return {static_cast<float>(rect.x), static_cast<float>(rect.y), static_cast<float>(rect.width),
            static_cast<float>(rect.height)};
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Открытая карта

void EditorApp::syncMap() {
    if (!m_project || m_currentMap.empty()) {
        m_mapLoad.reset();
        if (!m_map.id.empty()) {
            m_map = {};
        }
        return;
    }
    const data::MapIndexEntry* entry = mapIndex().find(m_currentMap);
    if (entry == nullptr) {
        m_currentMap.clear();
        m_mapLoad.reset();
        m_map = {};
        return;
    }
    const std::string path = std::string(kMapsDir) + entry->file;
    // Ключ разбора (EditorProject::mapParseKey): карта с ошибкой JSON (её номер правки — 0) сверяется по файлу на
    // диске и разбирается заново, когда её исправили, а не при каждой сверке.
    if (m_map.id != m_currentMap || m_map.path != path || m_map.stale || m_project->mapParseKey(path) != m_map.key) {
        if (m_stroke.active()) {
            endStroke();
        }
        // Та же карта (правка, новая графика тайлмапов) — сразу: документ уже в памяти, и окно показывает правку в
        // том же кадре. Другая карта — в фоне (шаг M12b): файл читается, карта разбирается, атлас собирается, пока
        // окно рисуется.
        if (m_map.id == m_currentMap && m_map.path == path && m_map.def) {
            m_mapLoad.reset();
            reloadMap();
            return;
        }
        if (!m_mapLoad || m_mapLoad->id != m_currentMap || m_mapLoad->path != path) {
            m_map = {};
            m_mapLoad.emplace();
            m_mapLoad->id = m_currentMap;
            m_mapLoad->path = path;
            m_mapLoad->parse = m_project->parseMapAsync(m_currentMap);
        }
        if (advanceMapLoad()) {
            MapLoad load = std::move(*m_mapLoad);
            m_mapLoad.reset();
            reloadMap(&load);
        }
    }
}

bool EditorApp::advanceMapLoad() {
    MapLoad& load = *m_mapLoad;
    if (!load.parsed) {
        if (!load.parse.ready()) {
            return false;
        }
        load.parsed = load.parse.failed()
                          ? EditorProject::ParsedMap{data::LoadResult<data::MapDef>::failure(load.parse.error()), {}}
                          : load.parse.take();
        if (!load.parsed->map) {
            return true; // ошибку покажет reloadMap
        }
        // Таблица — сразу (по тайлмапам, какие они сейчас), атлас и листы персонажей событий — в фоне.
        const data::MapDef& def = *load.parsed->map.value;
        load.table =
            std::make_shared<const data::MapTileTable>(def, m_project->tilemaps(), data::MapTileTable::Scope::Assigned);
        load.atlas = m_resources->buildTileAtlasAsync(load.table);
        std::vector<std::string> sheets;
        for (const data::MapEventDef& event : def.events) {
            if (!event.pages.front().graphic.sheet.empty()) {
                sheets.push_back(event.pages.front().graphic.sheet);
            }
        }
        load.sheets = m_resources->preloadSheets(sheets);
    }
    return load.atlas.ready() && load.sheets.ready();
}

bool EditorApp::loadingInBackground() {
    const auto pending = [](const auto& future) { return future.valid() && !future.ready(); };
    return m_opening || m_mapLoad || (m_resources && m_resources->loading()) ||
           (m_showParallax && m_map.parallax.loading()) || pending(m_assets.fontBytes) || pending(m_assets.textBytes) ||
           std::any_of(m_assets.soundReads.begin(), m_assets.soundReads.end(),
                       [&](const auto& read) { return pending(read.second); }) ||
           !m_conversions.empty(); // перевод звука в Ogg (M15e)
}

void EditorApp::reloadMap(MapLoad* prepared) {
    const core::ScopedTiming timing("map-reload");
    MapSession session;
    session.id = m_currentMap;
    session.path = m_project->mapPath(m_currentMap);
    data::LoadResult<data::MapDef> parsed =
        prepared != nullptr ? std::move(prepared->parsed->map) : m_project->parseMap(m_currentMap);
    // После разбора: он мог прочитать документ в память.
    session.key = prepared != nullptr ? prepared->parsed->key : m_project->mapParseKey(session.path);
    const bool sameMap = m_map.id == session.id;
    if (!parsed) {
        // Та же ошибка той же карты (разбор заново после проверки проекта, правки тайлсета) — в консоль только
        // один раз: окно карты показывает её и так.
        if (reportMapError(m_map.id, m_map.error, session.id, parsed.error)) {
            RCCFRG_LOG_WARN("editor", "%s", parsed.error.c_str());
        }
        if (sameMap && m_map.def) {
            // Правка сломала карту: показываем последнюю разобранную и ошибку (её место подсвечивают
            // панели), правка тайлов недоступна до исправления или отмены.
            m_map.error = std::move(parsed.error);
            m_map.errorField = std::move(parsed.field);
            m_map.key = session.key;
            m_map.stale = false;
            // Слой — в пределах показанной карты (правка, сломавшая карту, могла добавить слой).
            if (m_layer >= 0) {
                m_layer = std::min(m_layer, static_cast<int>(m_map.def->layers.size()) - 1);
            }
            return;
        }
        session.error = std::move(parsed.error);
        session.errorField = std::move(parsed.field);
        m_map = std::move(session);
        return;
    }
    session.def = std::move(*parsed.value);
    const data::MapDef& def = *session.def;
    // Таблица — по назначениям слоёв (рисование кистью её не перестраивает), атлас — из неё (M11a). Карта из фона
    // приходит с ними.
    std::vector<std::string> warnings;
    if (prepared != nullptr && prepared->atlas.ok()) {
        session.table = *prepared->table;
        gameplay::BuiltAtlas& built = prepared->atlas.get();
        session.atlas = OwnedAtlas(m_resources->uploadAtlas(built.image), &m_retiredTextures);
        warnings = std::move(built.image.errors);
        session.masters = std::move(built.masters);
    } else {
        session.table = data::MapTileTable(def, m_project->tilemaps(), data::MapTileTable::Scope::Assigned);
        session.atlas =
            OwnedAtlas(m_resources->buildTileAtlas(session.table, warnings, &session.masters), &m_retiredTextures);
    }
    // Ячейки за краем мастер-файла и непрочитанные файлы — прозрачны; в консоль — один раз на карту и текст.
    if (!warnings.empty() && reportMapError(m_map.id, m_atlasWarning, session.id, warnings.front())) {
        for (const std::string& warning : warnings) {
            RCCFRG_LOG_WARN("editor", "%s", warning.c_str());
        }
    }
    m_atlasWarning = warnings.empty() ? std::string() : warnings.front();
    for (const data::MapEventDef& event : def.events) {
        MapSession::EventSprite sprite;
        sprite.id = event.id;
        sprite.x = event.x;
        sprite.y = event.y;
        sprite.name = event.name;
        const data::EventPage& page = event.pages.front();
        const data::EventGraphic& graphic = page.graphic;
        sprite.tile = graphic.tile.empty() ? -1 : session.table.eventTile(graphic.tile);
        // Свет и тень (M13d, «Вид → Освещение и тени»): как у страницы в игре — свет страницы, иначе свет её тайла.
        sprite.shadow = page.castsShadow();
        sprite.light = page.light;
        if (const data::TableTile* tile = sprite.tile >= 0 ? session.table.tile(sprite.tile) : nullptr;
            !sprite.light && graphic.sheet.empty() && tile != nullptr) {
            sprite.light = tile->props.light;
        }
        sprite.soundRadius = page.sound ? page.sound->radius : 0;
        if (!graphic.sheet.empty()) {
            data::LoadResult<const gameplay::CharacterSheet*> sheet = m_resources->characterSheet(graphic.sheet);
            if (sheet) {
                sprite.sheet = *sheet.value;
                sprite.direction = graphic.direction;
            } else {
                RCCFRG_LOG_WARN("editor", "%s", sheet.error.c_str());
            }
        }
        session.events.push_back(sprite);
    }
    const int layers = static_cast<int>(def.layers.size());
    m_map = std::move(session);
    // Графика — когда сессия уже на месте: она держит указатели на таблицу и атлас сессии.
    // Тенетайлы (доработка M13d) — на своём слое: окно карты правит слои.
    m_map.tiles.build(m_renderer, m_map.atlas.get(), *m_map.def, m_map.table, MapSession::tileSize(), true);
    // Кисть хранит назначения слоя, на котором собрана, и переводится на слой мазка (paintStamp).
    fitReplaceTile();
    if (!sameMap) {
        m_fitPending = true;
        m_selection.reset();
        m_layerHidden.assign(static_cast<std::size_t>(layers), false);
        m_layer = std::min(m_layer, layers - 1);
        if (m_layer < 0 && m_layer != kRegionsLayer && m_layer != kEventsLayer) {
            m_layer = 0;
        }
    } else {
        m_layerHidden.resize(static_cast<std::size_t>(layers), false);
        if (m_layer >= layers) {
            m_layer = layers - 1;
        }
    }
}

std::vector<int> EditorApp::layerCells() const {
    const data::MapDef& def = *m_map.def;
    if (m_layer == kEventsLayer) {
        return {};
    }
    if (m_layer == kRegionsLayer) {
        std::vector<int> cells(static_cast<std::size_t>(def.width) * static_cast<std::size_t>(def.height), 0);
        for (std::size_t i = 0; i < def.regions.size() && i < cells.size(); ++i) {
            cells[i] = def.regions[i];
        }
        return cells;
    }
    return def.layers[static_cast<std::size_t>(m_layer)].tiles;
}

template <typename Op> void EditorApp::paint(Op&& op) {
    // Разбор карты старше документа (карту изменили посреди мазка): рисовать старым разбором нельзя — он
    // записал бы слой старого размера (или читал регионы за концом). syncMap() разбирает карту заново и
    // заканчивает мазок. Правки этого кадра до окна карты (размер в «Свойствах карты», отмена) окно
    // разбирает заново раньше (drawMapWindow) — мазок начинается уже по новому разбору.
    if (m_map.def && m_project->revision(m_map.path) != m_map.key.file.revision) {
        syncMap();
    }
    if (!m_map.def || !m_stroke.active() || !m_map.error.empty()) {
        return;
    }
    data::MapDef& def = *m_map.def;
    std::vector<int> cells = layerCells();
    const CellRect changed = op(GridRef{cells, def.width, def.height});
    if (changed.empty()) {
        return;
    }
    JsonDocument* document = m_project->edit(m_map.path);
    if (document == nullptr) {
        return;
    }
    writeMapCells(*document, m_layer, cells, changed.x, changed.y, changed.width, changed.height);
    if (m_layer == kRegionsLayer) {
        def.regions.assign(cells.begin(), cells.end());
        for (std::size_t i = 0; i < cells.size(); ++i) {
            def.regions[i] = static_cast<std::uint8_t>(std::clamp(cells[i], 0, 255));
        }
    } else {
        def.layers[static_cast<std::size_t>(m_layer)].tiles = std::move(cells);
        m_map.tiles.rebuild(def, {changed.x, changed.y, changed.x + changed.width - 1, changed.y + changed.height - 1});
    }
    m_map.passability.reset();
    m_map.key.file = m_project->stamp(m_map.path); // графика и разбор уже совпадают с документом
}

void EditorApp::beginStroke(const char* label) {
    if (m_stroke.active()) {
        endStroke();
    }
    m_stroke = Transaction(*m_project, label, {m_map.path});
}

void EditorApp::endStroke() {
    if (m_stroke.active()) {
        m_stroke.commit(m_history);
    }
}

TileBlock EditorApp::currentStamp() const {
    return m_layer == kRegionsLayer ? TileBlock::single(m_region) : m_stamp;
}

std::optional<TileBlock> EditorApp::paintStamp() {
    if (m_layer == kRegionsLayer) {
        return TileBlock::single(m_region);
    }
    const data::TileLayerDef* layer = m_map.layer(m_layer);
    if (layer == nullptr) {
        return std::nullopt;
    }
    const SlotLists current = slotsOf(*layer);
    if (m_stampSlots == current) {
        // Кисть собрана на этом слое. Сверка с таблицей — на случай правки тайлмапа после сборки кисти.
        std::optional<TileBlock> stamp =
            strokeStamp(m_stamp, false, m_region, m_map.table, static_cast<std::size_t>(m_layer));
        if (!stamp) {
            RCCFRG_LOG_WARN("editor", "В кисти есть тайлы, которых больше нет в тайлмапах карты, — кисть сброшена");
            setStamp(TileBlock::single(data::kNoTile), current);
        }
        return stamp;
    }
    // Кисть с другого слоя или карты: перевести по источнику (решение 8 плана M11). Источники, которых нет в
    // тайлмапах карты, пропускаются — иначе слой получил бы назначение без цели.
    int skipped = 0;
    TileBlock filtered = m_stamp;
    for (int& value : filtered.cells) {
        if (value != data::kNoTile && !refAvailable(tileRefOf(m_stampSlots, value))) {
            value = data::kNoTile;
            ++skipped;
        }
    }
    SlotLists target = current;
    TileBlock translated = translateBlock(filtered, m_stampSlots, target, skipped);
    if (skipped > 0) {
        RCCFRG_LOG_WARN("editor",
                        "Кисть: клеток пропущено — %d (источника нет в тайлмапах карты или у слоя нет места "
                        "для назначения)",
                        skipped);
    }
    if (target != current) {
        // Новые назначения слоя — тем же шагом истории, что и мазок; таблица и атлас — заново.
        JsonDocument* document = m_project->edit(m_map.path);
        if (document == nullptr) {
            return std::nullopt;
        }
        setLayerSlots(*document, m_layer, target);
        reloadMap();
        if (!m_map.def || !m_map.error.empty()) {
            return std::nullopt;
        }
    }
    setStamp(std::move(translated), target);
    return m_stamp;
}

bool EditorApp::refAvailable(const TileRef& ref) {
    if (ref.kind == data::CellKind::Empty || !m_map.def) {
        return false;
    }
    const std::vector<std::string>& tilemaps = m_map.def->tilemaps;
    if (std::find(tilemaps.begin(), tilemaps.end(), ref.slot.tilemap) == tilemaps.end()) {
        return false;
    }
    const data::TilemapDef* tilemap = m_project->tilemaps().find(ref.slot.tilemap);
    if (tilemap == nullptr) {
        return false;
    }
    switch (ref.kind) {
    case data::CellKind::Tile: {
        const data::TilesetDef* tileset = tilemap->tileset(ref.slot.id);
        return tileset != nullptr && tileset->cell(ref.column, ref.row) != nullptr;
    }
    case data::CellKind::Autotile:
        return tilemap->autotile(ref.slot.id) != nullptr;
    case data::CellKind::Anitile:
        return tilemap->anitile(ref.slot.id) != nullptr;
    case data::CellKind::Shadowtile: {
        const data::ShadowtileDef* shadowtile = tilemap->shadowtile(ref.slot.id);
        return shadowtile != nullptr && ref.column < shadowtile->width && ref.row < shadowtile->height &&
               tilemap->shadowtilePalette.cell(shadowtile->x + ref.column, shadowtile->y + ref.row) != nullptr;
    }
    case data::CellKind::Empty:
        break;
    }
    return false;
}

void EditorApp::setStamp(TileBlock stamp, SlotLists slots) {
    m_stamp = std::move(stamp);
    m_stampSlots = std::move(slots);
}

void EditorApp::pick(int x, int y) {
    if (!m_map.def || !m_map.def->contains(x, y) || m_layer == kEventsLayer) {
        return;
    }
    const std::vector<int> cells = layerCells();
    const int value =
        cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(m_map.def->width) + static_cast<std::size_t>(x)];
    if (m_layer == kRegionsLayer) {
        m_region = value;
        return;
    }
    const data::TileLayerDef* layer = m_map.layer(m_layer);
    if (layer == nullptr) {
        return;
    }
    if (data::cellKind(value) == data::CellKind::Shadowtile) {
        // Часть тенетайла — кистью весь мультитайл (как его ставит палитра).
        m_paletteTab = PaletteTab::Shadowtiles;
        m_selectPaletteTab = true;
        m_paletteSelection.reset();
        setStamp(shadowtileStamp(*layer, data::cellSlot(value)), slotsOf(*layer));
        return;
    }
    setStamp(TileBlock::single(value), slotsOf(*layer));
    m_paletteSelection.reset();
    m_selectPaletteTab = value != data::kNoTile;
    // Палитра показывает то, что взято пипеткой: вкладку вида и, у тайла, — тайлсет и ячейку.
    switch (data::cellKind(value)) {
    case data::CellKind::Tile:
        m_paletteTab = PaletteTab::Tilesets;
        m_paletteSlot = data::cellSlot(value);
        m_paletteSelection = CellRect{data::tileColumn(value), data::tileRow(value), 1, 1};
        break;
    case data::CellKind::Autotile:
        m_paletteTab = PaletteTab::Autotiles;
        break;
    case data::CellKind::Anitile:
        m_paletteTab = PaletteTab::Anitiles;
        break;
    case data::CellKind::Shadowtile:
    case data::CellKind::Empty:
        break;
    }
}

void EditorApp::copySelection(bool cut) {
    if (!m_map.def || !m_selection || m_layer == kEventsLayer) {
        return;
    }
    m_clipboard = copyBlock(layerCells(), m_map.def->width, m_map.def->height, *m_selection);
    m_clipboardRegions = m_layer == kRegionsLayer;
    const data::TileLayerDef* layer = m_map.layer(m_layer);
    m_clipboardSlots = layer != nullptr ? slotsOf(*layer) : SlotLists{};
    if (cut) {
        deleteSelection();
    }
}

void EditorApp::deleteSelection() {
    if (!m_map.def || !m_selection || m_layer == kEventsLayer || !m_map.error.empty()) {
        return;
    }
    beginStroke(tr("history.deleteCells"));
    const CellRect area = *m_selection;
    const int empty = m_layer == kRegionsLayer ? 0 : data::kNoTile;
    paint([&](GridRef grid) { return clearRect(grid, area, empty); });
    endStroke();
}

bool EditorApp::canPasteClipboard() const {
    // Регионы (0…255) в кисть тайлов не берутся (кисть слоя регионов — один номер). Тайлы с другого слоя или
    // карты кисть переводит на слой мазка по источнику (paintStamp).
    return m_map.def && !m_clipboard.empty() && !m_clipboardRegions;
}

void EditorApp::pasteClipboard() {
    if (!canPasteClipboard()) {
        if (!m_clipboard.empty()) {
            RCCFRG_LOG_WARN("editor", "Вставка: в буфере регионы, а не тайлы");
        }
        return;
    }
    setStamp(m_clipboard, m_clipboardSlots);
    m_paletteSelection.reset();
    m_tool = Tool::Pencil;
    m_selection.reset();
}

void EditorApp::setStart(int x, int y) {
    const std::string path = m_project->projectFileName();
    Transaction start(*m_project, tr("history.setStart"), {path});
    if (JsonDocument* project = m_project->edit(path)) {
        (*project)["start"]["map"] = m_map.id;
        (*project)["start"]["x"] = x;
        (*project)["start"]["y"] = y;
    }
    start.commit(m_history);
}

// ---------------------------------------------------------------------------------------------
// Окно карты

void EditorApp::drawMapWindow() {
    // Панели до окна карты могли изменить её в этом кадре: размер в «Свойствах карты» меняется, когда поле
    // теряет фокус, — тем же щелчком, что рисует по карте; Ctrl+Z и меню — тоже до окна. Окно (вид, клетка
    // под мышью, мазок и его шаг истории) — по разбору документа как он есть, иначе щелчок рисовал бы
    // старым разбором или пропадал.
    syncMap();
    const std::string title =
        (m_map.def ? trf("panel.mapNamed", mapDisplayName(m_map.id)) : std::string(tr("panel.map"))) + "###map";
    if (!ImGui::Begin(title.c_str(), nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    if (!m_map.def) {
        if (!m_map.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
            ImGui::TextWrapped("%s", m_map.error.c_str());
            ImGui::PopStyleColor();
            ImGui::TextDisabled("%s", tr("map.errorHint"));
        } else if (m_mapLoad) {
            drawLoadingFrame(ImGui::GetContentRegionAvail(), tr("map.loading"));
        } else {
            ImGui::TextDisabled("%s", tr("map.none"));
        }
        ImGui::End();
        return;
    }
    if (!m_map.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 120, 110, 255));
        ImGui::TextWrapped("%s", m_map.error.c_str());
        ImGui::PopStyleColor();
        ImGui::TextDisabled("%s", tr("map.errorTilesLocked"));
    }
    drawMapToolbar();
    drawMapCanvas();
    ImGui::End();
}

void EditorApp::drawMapToolbar() {
    struct ToolButton {
        Tool tool;
        const char* key;
        ImGuiKey shortcut;
    };
    static constexpr ToolButton kTools[] = {{Tool::Pencil, "tool.pencil", ImGuiKey_P},
                                            {Tool::Rectangle, "tool.rectangle", ImGuiKey_R},
                                            {Tool::Fill, "tool.fill", ImGuiKey_F},
                                            {Tool::Eyedropper, "tool.eyedropper", ImGuiKey_I},
                                            {Tool::Select, "tool.select", ImGuiKey_M}};
    const bool keys = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput &&
                      m_layer != kEventsLayer;
    ImGui::BeginDisabled(m_layer == kEventsLayer);
    for (const ToolButton& button : kTools) {
        const bool active = m_tool == button.tool;
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(tr(button.key)) || (keys && ImGui::IsKeyPressed(button.shortcut, false))) {
            m_tool = button.tool;
        }
        if (active) {
            ImGui::PopStyleColor();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s (%s)", tr(button.key), ImGui::GetKeyName(button.shortcut));
        }
        ImGui::SameLine();
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    if (ImGui::Button("-")) {
        m_viewTouched = true;
        const auto it =
            std::find_if(kZoomLevels.rbegin(), kZoomLevels.rend(), [&](float z) { return z < m_zoom - 1e-3f; });
        if (it != kZoomLevels.rend()) {
            m_zoom = *it;
        }
    }
    ImGui::SameLine();
    ImGui::Text("%d%%", static_cast<int>(std::lround(m_zoom * 100.0f)));
    ImGui::SameLine();
    if (ImGui::Button("+")) {
        m_viewTouched = true;
        const auto it =
            std::find_if(kZoomLevels.begin(), kZoomLevels.end(), [&](float z) { return z > m_zoom + 1e-3f; });
        if (it != kZoomLevels.end()) {
            m_zoom = *it;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("map.fit"))) {
        m_fitPending = true;
    }
    // Показ — второй строкой: в одну всё не помещается на узком окне.
    ImGui::Checkbox(tr("map.grid"), &m_showGrid);
    ImGui::SameLine();
    ImGui::Checkbox(tr("map.passability"), &m_showPassability);
    ImGui::SameLine();
    ImGui::Checkbox(tr("map.regions"), &m_showRegions);
    ImGui::SameLine();
    ImGui::Checkbox(tr("map.safeArea"), &m_showSafeArea);
    if (m_showSafeArea) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.0f);
        if (ImGui::BeginCombo("##aspect", kAspects[static_cast<std::size_t>(m_aspect)].label)) {
            for (int i = 0; i < static_cast<int>(kAspects.size()); ++i) {
                if (ImGui::Selectable(kAspects[static_cast<std::size_t>(i)].label, m_aspect == i)) {
                    m_aspect = i;
                }
            }
            ImGui::EndCombo();
        }
    }
}

void EditorApp::fitView(const ImVec2& canvasSize) {
    const data::MapDef& def = *m_map.def;
    const float width = static_cast<float>(def.width) * m_map.tileSize();
    const float height = static_cast<float>(def.height) * m_map.tileSize();
    m_zoom = kZoomLevels.front();
    for (const float zoom : kZoomLevels) {
        if (width * zoom <= canvasSize.x && height * zoom <= canvasSize.y) {
            m_zoom = zoom;
        }
    }
    m_scroll = ImVec2((width - canvasSize.x / m_zoom) / 2.0f, (height - canvasSize.y / m_zoom) / 2.0f);
    m_fitPending = false;
    m_viewTouched = false;
    m_fitSize = canvasSize;
}

ImVec2 EditorApp::worldToScreen(const ImVec2& origin, float x, float y) const {
    return {origin.x + (x - m_scroll.x) * m_zoom, origin.y + (y - m_scroll.y) * m_zoom};
}

std::optional<std::pair<int, int>> EditorApp::cellAt(const ImVec2& origin, const ImVec2& screen) const {
    if (!m_map.def) {
        return std::nullopt;
    }
    const float tile = m_map.tileSize();
    const float worldX = m_scroll.x + (screen.x - origin.x) / m_zoom;
    const float worldY = m_scroll.y + (screen.y - origin.y) / m_zoom;
    return std::make_pair(static_cast<int>(std::floor(worldX / tile)), static_cast<int>(std::floor(worldY / tile)));
}

void EditorApp::drawMapCallback(const ImDrawList* /*list*/, const ImDrawCmd* cmd) {
    static_cast<EditorApp*>(cmd->UserCallbackData)->renderMap(*cmd);
}

void EditorApp::renderMap(const ImDrawCmd& cmd) {
    if (!m_map.def || m_map.tiles.empty()) {
        return;
    }
    render::Renderer& renderer = ImGuiRenderer::current();
    renderer.setClip(ImGuiRenderer::clipRect(cmd));
    const render::RectF ui = ImGuiRenderer::uiView();
    if (tonePreviewShown()) {
        // «Вид → Тон экрана»: карта с тоном уже нарисована в цель (renderTonePreview) — её картинка во всё окно.
        const render::RenderTarget& toned = m_tonePreview.toned;
        renderer.setView(ui);
        renderer.drawSprite(toned.texture,
                            {0.0f, 0.0f, static_cast<float>(toned.width()), static_cast<float>(toned.height())},
                            {m_canvasMin.x, m_canvasMin.y, m_canvasSize.x, m_canvasSize.y});
        return;
    }
    if (filterPreviewShown()) {
        // «Вид → Фильтры плагинов» (M13e): карта через фильтры — в цели (renderFilterPreview), её картинка во всё окно.
        const render::RenderTarget& filtered = *m_filterPreview.result;
        renderer.setView(ui);
        renderer.drawSprite(filtered.texture,
                            {0.0f, 0.0f, static_cast<float>(filtered.width()), static_cast<float>(filtered.height())},
                            {m_canvasMin.x, m_canvasMin.y, m_canvasSize.x, m_canvasSize.y});
        return;
    }
    // Весь вид ImGui в мировых пикселях: левый верхний угол окна карты — m_scroll.
    renderer.setView({m_scroll.x - (m_canvasMin.x - ui.x) / m_zoom, m_scroll.y - (m_canvasMin.y - ui.y) / m_zoom,
                      ui.width / m_zoom, ui.height / m_zoom});
    drawMapWorld(renderer, {m_scroll.x, m_scroll.y, m_canvasSize.x / m_zoom, m_canvasSize.y / m_zoom});
}

void EditorApp::drawMapWorld(render::Renderer& renderer, const render::RectF& visible) {
    const data::MapDef& def = *m_map.def;
    const float tile = m_map.tileSize();
    // «Вид → Параллакс» (M13c): нижние слои — под всем, вместо тёмного фона карты (видны сквозь прозрачные тайлы и
    // за краем карты, как в игре).
    const bool parallax = m_showParallax && !def.parallax.empty() && featureOn("parallax"); // выключен (M14b) — нет
    if (parallax) {
        drawParallaxPreview(renderer, visible, data::ParallaxPlace::Below);
    }
    // Зацикленная карта (M13c): за краем — полупрозрачные копии её тайлов, как продолжение карты в игре.
    if (def.loop != data::MapLoop::None) {
        const float width = static_cast<float>(def.width) * tile;
        const float height = static_cast<float>(def.height) * tile;
        const render::WorldCopies copies = render::worldCopies(visible, width, height, def.loopsX(), def.loopsY());
        for (int copyY = copies.firstY; copyY <= copies.lastY; ++copyY) {
            for (int copyX = copies.firstX; copyX <= copies.lastX; ++copyX) {
                if (copyX == 0 && copyY == 0) {
                    continue;
                }
                const render::MeshDrawParams params{.colorMul = {0.55f, 0.55f, 0.6f, 0.55f},
                                                    .offsetX = static_cast<float>(copyX) * width,
                                                    .offsetY = static_cast<float>(copyY) * height};
                for (const bool above : {false, true}) {
                    for (std::size_t layer = 0; layer < def.layers.size(); ++layer) {
                        if (!m_layerHidden[layer]) {
                            m_map.tiles.draw(renderer, visible, above, m_time, static_cast<int>(layer), params);
                        }
                    }
                }
            }
        }
    }
    if (!parallax) {
        renderer.drawRect({0.0f, 0.0f, static_cast<float>(def.width) * tile, static_cast<float>(def.height) * tile},
                          render::Color::rgba8(16, 16, 20));
    }
    // «Вид → Освещение и тени» (M13d): маска теней — после нижних слоёв, перед персонажами, как в игре
    // (MapScene::draw); тенетайлы (доработка M13d) нарисованы на своих слоях — поверх маски они рисуются ещё раз, и
    // своя тень на них не ложится. Свет — после верхних слоёв и параллакса, до погоды.
    const bool lit = lightingPreviewShown();
    for (std::size_t layer = 0; layer < def.layers.size(); ++layer) {
        if (!m_layerHidden[layer]) {
            m_map.tiles.draw(renderer, visible, false, m_time, static_cast<int>(layer));
        }
    }
    if (lit) {
        m_lightingPreview.lighting.applyShadows(renderer);
        drawShadowtilePieces(renderer, visible);
    }
    for (const MapSession::EventSprite& event : m_map.events) {
        if (event.sheet == nullptr && event.tile >= 0) {
            // Тайл события — из атласа карты (анитайл — с кадром по времени).
            const data::TableTile* tableTile = m_map.table.tile(event.tile);
            const gameplay::TileAtlas& atlas = m_map.atlas.get();
            const int cell = tableTile != nullptr ? tableTile->frameCell(tableTile->frameAt(m_time)) : -1;
            const int page = atlas.pageOf(cell);
            if (page >= 0 && static_cast<std::size_t>(page) < atlas.pages.size()) {
                renderer.drawSprite(
                    atlas.pages[static_cast<std::size_t>(page)], atlas.cellRect(cell),
                    {static_cast<float>(event.x) * tile, static_cast<float>(event.y) * tile, tile, tile});
            }
            continue;
        }
        if (event.sheet == nullptr) {
            continue;
        }
        const data::CharacterSheetDef& sheet = event.sheet->def;
        const anim::FrameRect frame = anim::characterFrame(sheet, event.direction, 0);
        const float groundX = static_cast<float>(event.x) * tile + tile / 2.0f;
        const float groundY = static_cast<float>(event.y) * tile + tile;
        renderer.drawSprite(event.sheet->texture(), toRect(frame),
                            {groundX - static_cast<float>(sheet.anchorX), groundY - static_cast<float>(sheet.anchorY),
                             static_cast<float>(frame.width), static_cast<float>(frame.height)});
    }
    for (std::size_t layer = 0; layer < def.layers.size(); ++layer) {
        if (!m_layerHidden[layer]) {
            m_map.tiles.draw(renderer, visible, true, m_time, static_cast<int>(layer));
        }
    }
    if (parallax) {
        drawParallaxPreview(renderer, visible, data::ParallaxPlace::Above);
    }
    if (lit) {
        m_lightingPreview.lighting.applyLight(renderer);
    }
    drawWeatherPreview(renderer, visible); // «Вид → Погода» — поверх карты, как в игре
}

void EditorApp::drawShadowtilePieces(render::Renderer& renderer, const render::RectF& visible) {
    const gameplay::ShadowtileIndex& pieces = m_lightingPreview.pieces;
    const gameplay::TileAtlas& atlas = m_map.atlas.get();
    const float tile = m_map.tileSize();
    std::array<gameplay::PieceSprite, 4> sprites;
    pieces.forEachIn(visible, [&](std::size_t index) {
        const gameplay::ShadowtilePiece& piece = pieces[index];
        if (piece.layer < m_layerHidden.size() && m_layerHidden[piece.layer]) {
            return;
        }
        // Анитайл с тенью — кадр по времени, автотайл с тенью — четвертинки по соседям, как в игре.
        const data::TableTile* part = m_map.table.tile(piece.tile);
        const int count = part != nullptr ? gameplay::pieceSprites(atlas, *part, piece, m_time, tile, sprites) : 0;
        for (int i = 0; i < count; ++i) {
            const gameplay::PieceSprite& sprite = sprites[static_cast<std::size_t>(i)];
            renderer.drawSprite(*sprite.texture, sprite.source, sprite.target);
        }
    });
}

void EditorApp::drawParallaxPreview(render::Renderer& renderer, const render::RectF& visible,
                                    data::ParallaxPlace place) {
    // Слои изменились в «Свойствах карты» — текстуры по новым (кэш ресурсов отдаёт уже загруженные сразу).
    const std::vector<data::ParallaxLayer>& layers = m_map.def->parallax;
    if (layers != m_map.parallaxLayers) {
        m_map.parallax.reset(*m_resources, layers);
        m_map.parallaxLayers = layers;
    }
    // Вид окна — как камера в игре у этого места карты; время — шаги окна карты (автопрокрутка идёт).
    const gameplay::ParallaxFrame frame{visible, static_cast<double>(visible.x), static_cast<double>(visible.y),
                                        static_cast<double>(m_time), 0.0};
    m_map.parallax.draw(renderer, place, frame);
}

void EditorApp::drawMapCanvas() {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImVec2 size = ImGui::GetContentRegionAvail();
    size.y -= ImGui::GetTextLineHeightWithSpacing();
    if (size.x < 8.0f || size.y < 8.0f) {
        return;
    }
    m_canvasMin = origin;
    m_canvasSize = size;
    // Вписать карту при открытии и при смене размера окна, пока вид не трогали руками.
    if (m_fitPending || (!m_viewTouched && (size.x != m_fitSize.x || size.y != m_fitSize.y))) {
        fitView(size);
    }
    ImGui::InvisibleButton("canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList& drawList = *ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    drawList.PushClipRect(origin, end, true);
    drawList.AddRectFilled(origin, end, IM_COL32(36, 37, 42, 255));
    drawList.AddCallback(drawMapCallback, this);
    drawList.AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    drawMapOverlay(drawList, origin);
    drawList.PopClipRect();

    handleCanvasInput(origin, hovered);

    // Строка состояния.
    const data::MapDef& def = *m_map.def;
    std::string status = trf("map.status.size", std::to_string(def.width), std::to_string(def.height));
    if (m_hoverCell && def.contains(m_hoverCell->first, m_hoverCell->second)) {
        const auto [x, y] = *m_hoverCell;
        status += " · " + trf("map.status.cell", std::to_string(x), std::to_string(y));
        if (const data::TileLayerDef* layer = m_map.layer(m_layer)) {
            status +=
                " · " + tileRefLabel(tileRefOf(slotsOf(*layer), def.tileAt(static_cast<std::size_t>(m_layer), x, y)));
        }
        if (const int region = def.regionAt(x, y); region != 0) {
            status += " · " + trf("map.status.region", std::to_string(region));
        }
    }
    if (m_selection) {
        status += " · " +
                  trf("map.status.selection", std::to_string(m_selection->width), std::to_string(m_selection->height));
    }
    ImGui::TextDisabled("%s", status.c_str());

    if (ImGui::BeginPopup("cellmenu")) {
        const auto [x, y] = m_menuCell;
        ImGui::TextDisabled("%s", trf("map.status.cell", std::to_string(x), std::to_string(y)).c_str());
        ImGui::Separator();
        if (ImGui::MenuItem(tr("map.menu.playtestHere"))) {
            startPlaytest(m_map.id, m_menuCell);
        }
        if (ImGui::MenuItem(tr("map.menu.setStart"))) {
            setStart(x, y);
        }
        if (ImGui::MenuItem(tr("map.menu.pick"), nullptr, false, m_layer != kEventsLayer)) {
            pick(x, y);
        }
        drawCellEventMenu(x, y);
        ImGui::EndPopup();
    }
}

void EditorApp::drawCellEventMenu(int x, int y) {
    const JsonDocument* map = m_project->document(m_map.path);
    if (map == nullptr || !m_map.def || !m_map.def->contains(x, y)) {
        return;
    }
    ImGui::Separator();
    const int id = eventAt(*map, x, y);
    if (id != 0) {
        if (ImGui::MenuItem(tr("map.menu.editEvent"), "Enter")) {
            openMapEvent(id);
        }
        if (ImGui::MenuItem(tr("map.menu.copyEvent"), "Ctrl+C")) {
            copyMapEvent(id);
        }
    } else if (ImGui::MenuItem(tr("map.menu.newEvent"))) {
        openMapEvent(createMapEvent(x, y));
    }
    if (ImGui::MenuItem(tr("map.menu.pasteEvent"), "Ctrl+V", false, clipboardHas(ClipboardKind::Events))) {
        pasteMapEvents(x, y);
    }
    if (id != 0 && ImGui::MenuItem(tr("map.menu.deleteEvent"), "Delete")) {
        deleteMapEvent(id);
    }
}

void EditorApp::drawMapOverlay(ImDrawList& drawList, const ImVec2& origin) {
    const data::MapDef& def = *m_map.def;
    const float tile = m_map.tileSize();
    const float cell = tile * m_zoom;
    const auto screen = [&](int x, int y) {
        return worldToScreen(origin, static_cast<float>(x) * tile, static_cast<float>(y) * tile);
    };
    const int firstX = std::max(0, static_cast<int>(std::floor(m_scroll.x / tile)));
    const int firstY = std::max(0, static_cast<int>(std::floor(m_scroll.y / tile)));
    const int lastX =
        std::min(def.width - 1, static_cast<int>(std::floor((m_scroll.x + m_canvasSize.x / m_zoom) / tile)));
    const int lastY =
        std::min(def.height - 1, static_cast<int>(std::floor((m_scroll.y + m_canvasSize.y / m_zoom) / tile)));

    if (m_showGrid && cell >= 6.0f) {
        const ImU32 color = IM_COL32(255, 255, 255, 36);
        for (int x = firstX; x <= lastX + 1; ++x) {
            drawList.AddLine(screen(x, firstY), screen(x, lastY + 1), color);
        }
        for (int y = firstY; y <= lastY + 1; ++y) {
            drawList.AddLine(screen(firstX, y), screen(lastX + 1, y), color);
        }
    }
    drawList.AddRect(screen(0, 0), screen(def.width, def.height), IM_COL32(255, 255, 255, 90));

    const bool regions = m_showRegions || m_layer == kRegionsLayer;
    if (regions && !def.regions.empty()) {
        for (int y = firstY; y <= lastY; ++y) {
            for (int x = firstX; x <= lastX; ++x) {
                if (const int region = def.regionAt(x, y); region != 0) {
                    const ImVec2 a = screen(x, y);
                    drawList.AddRectFilled(a, screen(x + 1, y + 1), regionColor(region, 110));
                    if (cell >= 22.0f) {
                        drawList.AddText(ImVec2(a.x + 3.0f, a.y + 2.0f), IM_COL32(255, 255, 255, 230),
                                         std::to_string(region).c_str());
                    }
                }
            }
        }
    }

    if (m_showPassability) {
        if (!m_map.passability) {
            m_map.passability = physics::PassabilityGrid::build(def, m_map.table);
        }
        const ImU32 red = IM_COL32(255, 70, 60, 220);
        const float thickness = std::max(1.5f, cell / 16.0f);
        for (int y = firstY; y <= lastY; ++y) {
            for (int x = firstX; x <= lastX; ++x) {
                const data::SideMask sides = m_map.passability->blockedSides({x, y});
                if (sides == 0) {
                    continue;
                }
                const ImVec2 a = screen(x, y);
                const ImVec2 b = screen(x + 1, y + 1);
                if (sides == physics::kAllSides) {
                    const float inset = cell * 0.3f;
                    drawList.AddLine(ImVec2(a.x + inset, a.y + inset), ImVec2(b.x - inset, b.y - inset), red,
                                     thickness);
                    drawList.AddLine(ImVec2(b.x - inset, a.y + inset), ImVec2(a.x + inset, b.y - inset), red,
                                     thickness);
                    continue;
                }
                const float t = thickness;
                if ((sides & data::sideBit(data::Direction::Up)) != 0) {
                    drawList.AddRectFilled(a, ImVec2(b.x, a.y + t), red);
                }
                if ((sides & data::sideBit(data::Direction::Down)) != 0) {
                    drawList.AddRectFilled(ImVec2(a.x, b.y - t), b, red);
                }
                if ((sides & data::sideBit(data::Direction::Left)) != 0) {
                    drawList.AddRectFilled(a, ImVec2(a.x + t, b.y), red);
                }
                if ((sides & data::sideBit(data::Direction::Right)) != 0) {
                    drawList.AddRectFilled(ImVec2(b.x - t, a.y), b, red);
                }
            }
        }
    }

    // События и старт игры.
    const bool eventLayer = m_layer == kEventsLayer;
    for (const MapSession::EventSprite& event : m_map.events) {
        const ImVec2 a = screen(event.x, event.y);
        const ImVec2 b = screen(event.x + 1, event.y + 1);
        // Источник звука (M15b): на краю круга радиуса громкость падает до нуля. Круги — на слое событий, у
        // выбранного события — всегда.
        const bool selectedEvent = event.id == m_selectedEvent || (m_event.kind == EventTarget::Kind::Map &&
                                                                   m_event.mapId == m_map.id && m_event.id == event.id);
        if (event.soundRadius > 0 && (eventLayer || selectedEvent)) {
            const ImVec2 center((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
            const float radius = (b.x - a.x) * static_cast<float>(event.soundRadius);
            if (selectedEvent) {
                drawList.AddCircleFilled(center, radius, IM_COL32(110, 230, 210, 28), 64);
            }
            drawList.AddCircle(center, radius, IM_COL32(110, 230, 210, selectedEvent ? 230 : 120), 64,
                               selectedEvent ? 2.0f : 1.0f);
        }
        if (event.sheet == nullptr && event.tile < 0) {
            drawList.AddRectFilled(a, b, IM_COL32(90, 160, 255, eventLayer ? 110 : 70));
        }
        const bool selected = event.id == m_selectedEvent || (m_event.kind == EventTarget::Kind::Map &&
                                                              m_event.mapId == m_map.id && m_event.id == event.id);
        drawList.AddRect(a, b, selected ? IM_COL32(255, 220, 80, 255) : IM_COL32(120, 190, 255, eventLayer ? 255 : 220),
                         2.0f, selected ? 3.0f : 1.5f);
        if (cell >= 22.0f) {
            drawList.AddText(ImVec2(a.x + 3.0f, a.y + 1.0f), IM_COL32(200, 230, 255, 255),
                             std::to_string(event.id).c_str());
        }
        if (m_draggingEvent && event.id == m_selectedEvent && m_hoverCell &&
            def.contains(m_hoverCell->first, m_hoverCell->second)) {
            const auto [hx, hy] = *m_hoverCell;
            drawList.AddRect(screen(hx, hy), screen(hx + 1, hy + 1), IM_COL32(255, 220, 80, 200), 2.0f, 2.0f);
        }
    }
    if (const JsonDocument* project = m_project->document(m_project->projectFileName());
        project != nullptr && project->contains("start") && stringOr((*project)["start"], "map") == m_map.id) {
        const JsonDocument& start = (*project)["start"];
        const int x = intOr(start, "x", 0);
        const int y = intOr(start, "y", 0);
        drawList.AddRect(screen(x, y), screen(x + 1, y + 1), IM_COL32(120, 255, 140, 255), 2.0f, 2.5f);
        drawList.AddText(ImVec2(screen(x, y).x + 3.0f, screen(x, y + 1).y - ImGui::GetFontSize() - 1.0f),
                         IM_COL32(150, 255, 170, 255), tr("map.start"));
    }

    // Выделение и курсор инструмента.
    if (m_selection) {
        CellRect area = *m_selection;
        if (m_moving && m_hoverCell) {
            area.x += m_hoverCell->first - m_dragStart.first;
            area.y += m_hoverCell->second - m_dragStart.second;
        }
        drawList.AddRect(screen(area.x, area.y), screen(area.x + area.width, area.y + area.height),
                         IM_COL32(255, 220, 80, 255), 0.0f, 2.0f);
    }
    if (m_hoverCell && !m_panning) {
        const auto [hx, hy] = *m_hoverCell;
        CellRect cursor{hx, hy, 1, 1};
        if (m_tool == Tool::Pencil) {
            const TileBlock stamp = currentStamp();
            cursor = {hx, hy, stamp.width, stamp.height};
        } else if (m_tool == Tool::Rectangle && m_painting) {
            cursor = CellRect::fromCorners(m_dragStart.first, m_dragStart.second, hx, hy);
        }
        if (m_tool != Tool::Select || eventLayer) {
            if (eventLayer) {
                cursor = {hx, hy, 1, 1};
            }
            drawList.AddRect(screen(cursor.x, cursor.y), screen(cursor.x + cursor.width, cursor.y + cursor.height),
                             IM_COL32(255, 255, 255, 220), 0.0f, 2.0f);
        }
    }

    // Рамка безопасной области 1280×720 и видимая область плеера на экране выбранных пропорций —
    // как камера игры, если герой стоит в клетке под мышью (у края карты камера упирается в край).
    if (m_showSafeArea) {
        const AspectPreview& aspect = kAspects[static_cast<std::size_t>(m_aspect)];
        const render::Viewport viewport = render::computeViewport(aspect.width, aspect.height);
        const auto visibleWidth = static_cast<float>(viewport.visibleWidth);
        const auto visibleHeight = static_cast<float>(viewport.visibleHeight);
        float heroX = (m_scroll.x + m_canvasSize.x / m_zoom / 2.0f);
        float heroY = (m_scroll.y + m_canvasSize.y / m_zoom / 2.0f);
        if (m_hoverCell) {
            heroX = (static_cast<float>(m_hoverCell->first) + 0.5f) * tile;
            heroY = (static_cast<float>(m_hoverCell->second) + 0.5f) * tile;
        }
        render::Camera2D camera =
            render::followCamera(heroX, heroY, visibleWidth, visibleHeight, static_cast<float>(def.width) * tile,
                                 static_cast<float>(def.height) * tile, 1.0);
        // По зацикленной оси край не держит камеру (M13c).
        if (def.loopsX()) {
            camera.x = std::round(heroX - visibleWidth / 2.0f);
        }
        if (def.loopsY()) {
            camera.y = std::round(heroY - visibleHeight / 2.0f);
        }
        const ImVec2 a = worldToScreen(origin, camera.x, camera.y);
        const ImVec2 b = worldToScreen(origin, camera.x + visibleWidth, camera.y + visibleHeight);
        drawList.AddRect(a, b, IM_COL32(110, 210, 255, 230), 0.0f, 2.0f);
        const float safeX = camera.x + (visibleWidth - 1280.0f) / 2.0f;
        const float safeY = camera.y + (visibleHeight - 720.0f) / 2.0f;
        drawList.AddRect(worldToScreen(origin, safeX, safeY), worldToScreen(origin, safeX + 1280.0f, safeY + 720.0f),
                         IM_COL32(255, 230, 90, 230), 0.0f, 2.0f);
        drawList.AddText(ImVec2(a.x + 4.0f, a.y + 2.0f), IM_COL32(110, 210, 255, 255),
                         trf("map.safeAreaLabel", aspect.label).c_str());
    }
}

void EditorApp::handleEventLayerInput(int x, int y, bool hovered) {
    const JsonDocument* map = m_project->document(m_map.path);
    if (map == nullptr) {
        return;
    }
    const data::MapDef& def = *m_map.def;
    const int cellX = std::clamp(x, 0, def.width - 1);
    const int cellY = std::clamp(y, 0, def.height - 1);
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && def.contains(x, y)) {
        // Двойной щелчок: открыть событие, по пустой клетке — создать.
        m_draggingEvent = false;
        const int id = eventAt(*map, x, y);
        openMapEvent(id != 0 ? id : createMapEvent(x, y));
        return;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_selectedEvent = def.contains(x, y) ? eventAt(*map, x, y) : 0;
        m_draggingEvent = m_selectedEvent != 0;
        m_dragStart = {cellX, cellY};
    }
    if (m_draggingEvent && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_draggingEvent = false;
        if (cellX != m_dragStart.first || cellY != m_dragStart.second) {
            moveMapEvent(m_selectedEvent, cellX, cellY);
        }
    }
    if (hovered && !m_draggingEvent) {
        if (const int id = eventAt(*map, x, y); id != 0) {
            const int index = eventIndex(*map, id);
            const std::string name = stringOr((*map)["events"][static_cast<std::size_t>(index)], "name");
            ImGui::SetTooltip("%s", trf("map.eventTooltip", std::to_string(id), name).c_str());
        }
    }
    if (!ImGui::IsWindowFocused() || ImGui::GetIO().WantTextInput) {
        return;
    }
    const std::pair<int, int> target = m_hoverCell ? std::make_pair(cellX, cellY) : m_dragStart;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C) && m_selectedEvent != 0) {
        copyMapEvent(m_selectedEvent);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X) && m_selectedEvent != 0) {
        copyMapEvent(m_selectedEvent);
        deleteMapEvent(m_selectedEvent);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V)) {
        pasteMapEvents(target.first, target.second);
    }
    if (ImGui::Shortcut(ImGuiKey_Delete) && m_selectedEvent != 0) {
        deleteMapEvent(m_selectedEvent);
    }
    if ((ImGui::Shortcut(ImGuiKey_Enter) || ImGui::Shortcut(ImGuiKey_KeypadEnter)) && m_selectedEvent != 0) {
        openMapEvent(m_selectedEvent);
    }
    if (ImGui::Shortcut(ImGuiKey_Escape)) {
        m_selectedEvent = 0;
    }
}

void EditorApp::handleCanvasInput(const ImVec2& origin, bool hovered) {
    ImGuiIO& io = ImGui::GetIO();
    const data::MapDef& def = *m_map.def;
    const std::optional<std::pair<int, int>> cell = cellAt(origin, io.MousePos);
    m_hoverCell = hovered ? cell : std::nullopt;

    // Прокрутка: средняя кнопка или пробел + левая.
    const bool space = ImGui::IsKeyDown(ImGuiKey_Space) && !io.WantTextInput;
    if (hovered &&
        (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) || (space && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))) {
        m_panning = true;
    }
    if (m_panning) {
        m_viewTouched = true;
        if (ImGui::IsMouseDown(ImGuiMouseButton_Middle) || ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            m_scroll.x -= io.MouseDelta.x / m_zoom;
            m_scroll.y -= io.MouseDelta.y / m_zoom;
        } else {
            m_panning = false;
        }
        return;
    }
    // Масштаб колесом: точка под мышью остаётся на месте.
    if (hovered && io.MouseWheel != 0.0f) {
        m_viewTouched = true;
        const float before = m_zoom;
        if (io.MouseWheel > 0.0f) {
            const auto it =
                std::find_if(kZoomLevels.begin(), kZoomLevels.end(), [&](float z) { return z > m_zoom + 1e-3f; });
            m_zoom = it != kZoomLevels.end() ? *it : m_zoom;
        } else {
            const auto it =
                std::find_if(kZoomLevels.rbegin(), kZoomLevels.rend(), [&](float z) { return z < m_zoom - 1e-3f; });
            m_zoom = it != kZoomLevels.rend() ? *it : m_zoom;
        }
        const float mouseX = io.MousePos.x - origin.x;
        const float mouseY = io.MousePos.y - origin.y;
        m_scroll.x += mouseX / before - mouseX / m_zoom;
        m_scroll.y += mouseY / before - mouseY / m_zoom;
    }
    if (!cell) {
        return;
    }
    // Обычные переменные, а не структурная привязка: их захватывают лямбды ниже.
    const int x = cell->first;
    const int y = cell->second;

    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        m_menuCell = *cell;
        ImGui::OpenPopup("cellmenu");
    }

    if (m_layer == kEventsLayer) {
        handleEventLayerInput(x, y, hovered);
        return;
    }
    // Карта с ошибкой показана последней разобранной: тайлы правятся только после исправления.
    if (!m_map.error.empty()) {
        return;
    }

    // Нажатие.
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_dragStart = *cell;
        m_lastCell = *cell;
        switch (m_tool) {
        case Tool::Pencil:
            // Мазок — до штампа: перевод кисти на слой может добавить ему назначения тем же шагом истории.
            beginStroke(tr("tool.pencil"));
            if (const std::optional<TileBlock> stamp = paintStamp()) {
                paint([&](GridRef grid) { return applyStamp(grid, *stamp, x, y); });
                m_painting = true;
            } else {
                endStroke();
            }
            break;
        case Tool::Rectangle:
            m_painting = true;
            break;
        case Tool::Fill:
            beginStroke(tr("tool.fill"));
            if (const std::optional<TileBlock> stamp = paintStamp()) {
                paint([&](GridRef grid) { return floodFill(grid, *stamp, x, y); });
            }
            endStroke();
            break;
        case Tool::Eyedropper:
            pick(x, y);
            m_tool = Tool::Pencil;
            break;
        case Tool::Select:
            if (m_selection && m_selection->contains(x, y)) {
                m_moving = true;
                m_moveBlock = copyBlock(layerCells(), def.width, def.height, *m_selection);
            } else {
                m_selecting = true;
                m_selection = CellRect{x, y, 1, 1}.clipped(def.width, def.height);
                if (m_selection->empty()) {
                    m_selection.reset();
                }
            }
            m_painting = true;
            break;
        }
    }

    // Перетаскивание.
    if (m_painting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (m_tool == Tool::Pencil && *cell != m_lastCell) {
            if (const std::optional<TileBlock> stamp = paintStamp()) {
                for (const std::pair<int, int>& point : lineCells(m_lastCell, *cell)) {
                    paint([&](GridRef grid) { return applyStamp(grid, *stamp, point.first, point.second); });
                }
            }
            m_lastCell = *cell;
        } else if (m_tool == Tool::Select && m_selecting) {
            const CellRect area =
                CellRect::fromCorners(m_dragStart.first, m_dragStart.second, x, y).clipped(def.width, def.height);
            if (!area.empty()) {
                m_selection = area;
            }
        }
    }

    // Отпускание.
    if (m_painting && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        m_painting = false;
        if (m_tool == Tool::Pencil) {
            endStroke();
        } else if (m_tool == Tool::Rectangle) {
            beginStroke(tr("tool.rectangle"));
            if (const std::optional<TileBlock> stamp = paintStamp()) {
                const CellRect area = CellRect::fromCorners(m_dragStart.first, m_dragStart.second, x, y);
                paint([&](GridRef grid) { return fillRect(grid, *stamp, area); });
            }
            endStroke();
        } else if (m_tool == Tool::Select && m_moving) {
            m_moving = false;
            const int dx = x - m_dragStart.first;
            const int dy = y - m_dragStart.second;
            if ((dx != 0 || dy != 0) && m_selection) {
                const CellRect from = *m_selection;
                const TileBlock block = m_moveBlock;
                const int empty = m_layer == kRegionsLayer ? 0 : data::kNoTile;
                beginStroke(tr("tool.move"));
                paint([&](GridRef grid) {
                    const CellRect cleared = clearRect(grid, from, empty);
                    return cleared.united(applyStamp(grid, block, from.x + dx, from.y + dy, false));
                });
                endStroke();
                const CellRect moved =
                    CellRect{from.x + dx, from.y + dy, from.width, from.height}.clipped(def.width, def.height);
                m_selection = moved.empty() ? std::nullopt : std::optional<CellRect>(moved);
            }
        }
        m_selecting = false;
    }

    // Клавиши выделения: только когда окно карты в фокусе.
    if (ImGui::IsWindowFocused() && !io.WantTextInput) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) {
            copySelection(false);
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_X)) {
            copySelection(true);
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_V)) {
            pasteClipboard();
        }
        if (ImGui::Shortcut(ImGuiKey_Delete)) {
            deleteSelection();
        }
        if (ImGui::Shortcut(ImGuiKey_Escape)) {
            m_selection.reset();
        }
    }
}

} // namespace rccfrg::editor
