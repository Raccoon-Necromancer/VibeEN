// Окно «Тайлмаппер» (M11a; строка окон engineer): тайлмапы проекта — мастер-файлы (1–5 изображений папки
// assets/tilesets/), тайлсеты, автотайлы, анитайлы и тенетайлы (доработка M13d) со свойствами тайлов. Слева — список
// тайлмапов и поля выбранного; справа — вкладки разделов: палитра (ячейки 48×48) и мастер-файл с сеткой 48×48. Режим
// «Вставка» — ячейки палитры из мастер-файла (тайл, блок автотайла, кадры анитайла), режим «Свойства» — кисти
// проходимости, сторон и terrain-тега. Каждая правка и мазок кистью — шаг истории; правка, которая отнимает у
// карт нарисованное (решение 4 плана M11), сначала спрашивает.

#include "editor_app.hpp"
#include "tile_images.hpp"

#include <rccfrg/anim/sprite_sheet.hpp>
#include <rccfrg/editor/terms.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

namespace rccfrg::editor {

namespace {

constexpr const char* kPassages[] = {"passable", "blocked", "above"};

// Текст с переносом по видимой ширине окна. TextWrapped в окне с прокруткой вбок переносит по ширине содержимого:
// длинная строка сама держала бы эту ширину и уходила вправо.
void textWrapped(const char* text) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() +
                           std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 10.0f));
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
}

// Подсказка серым с переносом по ширине окна (длинные подсказки не обрезаются краем).
void hintWrapped(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    textWrapped(text);
    ImGui::PopStyleColor();
}

data::Passage passageOf(int index) {
    return index == 1 ? data::Passage::Blocked : index == 2 ? data::Passage::Above : data::Passage::Passable;
}

int passageIndex(data::Passage passage) {
    return passage == data::Passage::Blocked ? 1 : passage == data::Passage::Above ? 2 : 0;
}

const char* passageKey(data::Passage passage) {
    return passage == data::Passage::Blocked ? "palette.blocked"
           : passage == data::Passage::Above ? "palette.above"
                                             : "palette.passable";
}

// Предпросмотр форм автотайла: пруд неправильной формы с островом и заливом — видны края, внешние и
// внутренние углы.
constexpr int kPreviewWidth = 8;
constexpr int kPreviewHeight = 6;
constexpr const char* kPreviewShape[kPreviewHeight] = {
    "........", //
    ".###.##.", //
    ".######.", //
    ".##.###.", //
    "..####..", //
    "........",
};

template <class Item> Item* itemAt(std::vector<Item>& items, int column, int row) {
    for (Item& item : items) {
        if (item.x == column && item.y == row) {
            return &item;
        }
    }
    return nullptr;
}

template <class Item> const Item* itemAt(const std::vector<Item>& items, int column, int row) {
    for (const Item& item : items) {
        if (item.x == column && item.y == row) {
            return &item;
        }
    }
    return nullptr;
}

// Свободный ID: 1, 2, 3… до limit; 0 — мест нет.
template <class Item> int freeId(const std::vector<Item>& items, int limit) {
    for (int id = 1; id <= limit; ++id) {
        if (std::none_of(items.begin(), items.end(), [&](const Item& item) { return item.id == id; })) {
            return id;
        }
    }
    return 0;
}

// Номера мастер-файлов во всех ячейках тайлмапа: remap(old) — новый номер или -1 (ячейка пропадает: ячейка
// палитры пустеет, автотайл удаляется, кадр анитайла убирается; анитайл без кадров удаляется).
void remapImages(data::TilemapDef& tilemap, const std::function<int(int)>& remap) {
    for (data::TilesetDef& tileset : tilemap.tilesets) {
        for (data::PaletteCell& cell : tileset.cells) {
            if (!cell.filled) {
                continue;
            }
            const int image = remap(cell.src.image);
            if (image < 0) {
                cell = {};
            } else {
                cell.src.image = image;
            }
        }
    }
    std::erase_if(tilemap.autotiles, [&](data::AutotileDef& autotile) {
        const int image = remap(autotile.src.image);
        autotile.src.image = image;
        return image < 0;
    });
    std::erase_if(tilemap.anitiles, [&](data::AnitileDef& anitile) {
        std::erase_if(anitile.frames, [&](data::ImageCell& frame) {
            frame.image = remap(frame.image);
            return frame.image < 0;
        });
        return anitile.frames.empty();
    });
    // Ячейки палитры тенетайлов пустеют, как у тайлсета; сами тенетайлы остаются (их пустые части не рисуются).
    for (data::PaletteCell& cell : tilemap.shadowtilePalette.cells) {
        if (!cell.filled) {
            continue;
        }
        const int image = remap(cell.src.image);
        if (image < 0) {
            cell = {};
        } else {
            cell.src.image = image;
        }
    }
}

// Сетка палитры: columns × rows ячеек по cell точек от текущего места окна; draw рисует видимые ячейки.
struct GridState {
    ImVec2 origin;
    float cell = 0.0f;
    bool hovered = false;
    int column = -1; // ячейка под мышью
    int row = -1;
    ImVec2 fraction; // место мыши внутри ячейки (0–1)
};

GridState drawGrid(const char* id, int columns, int rows, float cell,
                   const std::function<void(ImDrawList&, int, int, ImVec2, ImVec2)>& draw) {
    GridState state;
    state.origin = ImGui::GetCursorScreenPos();
    state.cell = cell;
    const ImVec2 size(cell * static_cast<float>(columns), cell * static_cast<float>(rows));
    ImGui::InvisibleButton(id, ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    state.hovered = ImGui::IsItemHovered();
    ImDrawList& list = *ImGui::GetWindowDrawList();
    list.AddRectFilled(state.origin, ImVec2(state.origin.x + size.x, state.origin.y + size.y),
                       IM_COL32(20, 20, 24, 255));
    const GridSpan span = visibleCells(list, state.origin, ImVec2(cell, cell), columns, rows);
    for (int row = span.firstRow; row < span.lastRow; ++row) {
        for (int column = span.firstColumn; column < span.lastColumn; ++column) {
            const ImVec2 a(state.origin.x + static_cast<float>(column) * cell,
                           state.origin.y + static_cast<float>(row) * cell);
            const ImVec2 b(a.x + cell, a.y + cell);
            draw(list, column, row, a, b);
            list.AddRect(a, b, IM_COL32(0, 0, 0, 70));
        }
    }
    if (state.hovered) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float fx = (mouse.x - state.origin.x) / cell;
        const float fy = (mouse.y - state.origin.y) / cell;
        state.column = std::clamp(static_cast<int>(fx), 0, std::max(0, columns - 1));
        state.row = std::clamp(static_cast<int>(fy), 0, std::max(0, rows - 1));
        state.fraction = ImVec2(fx - static_cast<float>(state.column), fy - static_cast<float>(state.row));
    }
    return state;
}

// Высота палитры и мастер-файла раздела: остаток окна, но не меньше шести ячеек — в низком окне правая часть
// Тайлмаппера прокручивается целиком.
float sectionHeight() {
    return std::max(ImGui::GetContentRegionAvail().y, static_cast<float>(data::kTileSize) * 6.0f);
}

// Ширина мастер-файла раздела (справа от палитры): остаток строки, но не меньше 28 строк шрифта — в узком окне
// правая часть Тайлмаппера прокручивается вбок, а поля ячейки не обрезаются.
float masterMinWidth() {
    return ImGui::GetFontSize() * 28.0f;
}

float masterWidth() {
    return std::max(ImGui::GetContentRegionAvail().x, masterMinWidth());
}

// Ширина палитры раздела: половина строки; в узком окне она сужается первой (до четырёх ячеек), чтобы мастер-файлу
// хватило места.
float paletteWidth() {
    const float avail = ImGui::GetContentRegionAvail().x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    return std::max(static_cast<float>(data::kTileSize) * 4.0f,
                    std::min(avail * 0.5f - spacing, avail - masterMinWidth() - spacing));
}

ImVec2 cellCorner(const GridState& grid, int column, int row) {
    return {grid.origin.x + static_cast<float>(column) * grid.cell,
            grid.origin.y + static_cast<float>(row) * grid.cell};
}

void outline(const GridState& grid, int column, int row, int columns, int rows, ImU32 color, float thickness) {
    const ImVec2 a = cellCorner(grid, column, row);
    ImGui::GetWindowDrawList()->AddRect(
        a, ImVec2(a.x + grid.cell * static_cast<float>(columns), a.y + grid.cell * static_cast<float>(rows)), color,
        0.0f, thickness);
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Окно

void EditorApp::openTilemapper(const std::string& id) {
    m_showTilemapper = true;
    m_focusTilemapper = 3;
    if (!id.empty() && id != m_tilemapper.id) {
        m_tilemapper.id = id;
        m_tilemapper.column = 0;
        m_tilemapper.row = 0;
        m_tilemapper.frame = -1;
        m_tilemapper.newId.clear();
    }
}

void EditorApp::commitTilemap(const data::TilemapDef& after, const std::string& label) {
    // Мазок кистью свойств ничего у карт не отнимает: без пересчёта мест использования на каждой ячейке.
    if (m_tilemapper.stroke.active()) {
        applyTilemap(*m_project, m_tilemapper.stroke, after);
        return;
    }
    std::vector<TileLoss> losses = tilemapLosses(*m_project, after.id, &after);
    if (!losses.empty()) {
        m_tilemapper.ask = true;
        m_tilemapper.pending = after;
        m_tilemapper.pendingLabel = label;
        m_tilemapper.losses = std::move(losses);
        return;
    }
    Transaction edit(*m_project, label, {});
    applyTilemap(*m_project, edit, after);
    edit.commit(m_history);
}

void EditorApp::drawTilemapLossModal() {
    if (m_tilemapper.ask) {
        m_tilemapper.ask = false;
        ImGui::OpenPopup("###tilemaploss");
    }
    if (!ImGui::BeginPopupModal((std::string(tr("tilemapper.lossTitle")) + "###tilemaploss").c_str(), nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::TextUnformatted(m_tilemapper.pending ? tr("tilemapper.lossAsk") : tr("tilemapper.deleteAsk"));
    for (const TileLoss& loss : m_tilemapper.losses) {
        ImGui::BulletText("%s", trf("tilemapper.lossLine", mapDisplayName(loss.map), std::to_string(loss.cells),
                                    std::to_string(loss.slots), std::to_string(loss.events))
                                    .c_str());
    }
    ImGui::TextDisabled("%s", tr("tilemapper.lossUndo"));
    if (ImGui::Button(tr("tilemapper.lossApply"))) {
        Transaction edit(*m_project, m_tilemapper.pendingLabel, {});
        if (m_tilemapper.pending) {
            applyTilemap(*m_project, edit, *m_tilemapper.pending);
        } else {
            deleteTilemap(*m_project, edit, m_tilemapper.id);
        }
        edit.commit(m_history);
        m_tilemapper.pending.reset();
        m_tilemapper.losses.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("modal.cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        m_tilemapper.pending.reset();
        m_tilemapper.losses.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void EditorApp::drawTilemapper() {
    focusWindowFrames(m_focusTilemapper, "###tilemapper");
    defaultWindowRect(0.06f, 0.04f, 0.86f, 0.9f);
    if (!ImGui::Begin(windowTitle("panel.tilemapper", "tilemapper").c_str(), &m_showTilemapper)) {
        ImGui::End();
        return;
    }
    // Мазок кистью свойств кончается, когда кнопку отпустили (где угодно).
    if (m_tilemapper.stroke.active() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_tilemapper.stroke.commit(m_history);
        m_tilemapper.stroke = {};
        m_tilemapper.strokeCells.clear();
    }
    const float left = ImGui::GetFontSize() * 15.0f;
    ImGui::BeginChild("list", ImVec2(left, 0.0f), ImGuiChildFlags_ResizeX | ImGuiChildFlags_Borders);
    drawTilemapperList();
    ImGui::EndChild();
    ImGui::SameLine();
    // Правая часть прокручивается в обе стороны: в небольшом окне поля и палитры не сжимаются и не обрезаются.
    ImGui::BeginChild("tilemap", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    // Копия тайлмапа на кадр: правка разбирает тайлмапы заново, а палитры кадра рисуются по этой копии.
    const data::TilemapDef* found = m_project->tilemaps().find(m_tilemapper.id);
    if (found == nullptr) {
        textWrapped(tr(m_project->tilemaps().tilemaps.empty() ? "tilemapper.none" : "tilemapper.pick"));
    } else {
        const data::TilemapDef tilemap = *found;
        // Ошибка файла (правили вне редактора): тайлмап показан по последнему исправному разбору.
        const std::string path = tilemapPath(tilemap.id);
        if (const std::uint64_t revision = m_project->revision(path); revision != m_tilemapper.errorRevision) {
            m_tilemapper.errorRevision = revision;
            m_tilemapper.error.clear();
            if (const JsonDocument* document = m_project->document(path)) {
                (void)tilemapOf(*document, &m_tilemapper.error);
            }
        }
        if (!m_tilemapper.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 130, 115, 255));
            textWrapped(m_tilemapper.error.c_str());
            ImGui::PopStyleColor();
        }
        drawTilemapperFields(tilemap);
        drawTilemapperSection(tilemap);
    }
    ImGui::EndChild();
    drawTilemapLossModal();
    ImGui::End();
}

void EditorApp::drawTilemapperList() {
    const std::vector<std::string> ids = tilemapIds(*m_project);
    const auto create = [&](const data::TilemapDef& tilemap, const std::string& label) {
        Transaction edit(*m_project, label, {});
        std::string error;
        if (!createTilemap(*m_project, edit, tilemap, error)) {
            edit.cancel();
            showError(error);
            return;
        }
        edit.commit(m_history);
        openTilemapper(tilemap.id);
    };
    if (ImGui::Button(tr("tilemapper.new"))) {
        const std::vector<std::string> images = assetFiles("assets/tilesets", false);
        if (images.empty()) {
            showError(tr("tilemapper.noImages"));
        } else {
            const std::string id = uniqueTilemapId(*m_project);
            create(newTilemap(id, trf("tilemapper.newName", std::to_string(ids.size() + 1)), images.front()),
                   trf("history.newTilemap", id));
        }
    }
    ImGui::SameLine();
    const data::TilemapDef* selected = m_project->tilemaps().find(m_tilemapper.id);
    ImGui::BeginDisabled(selected == nullptr);
    if (ImGui::Button(tr("tilemapper.copy")) && selected != nullptr) {
        data::TilemapDef copy = *selected;
        copy.id = uniqueTilemapId(*m_project, selected->id);
        copy.name = trf("tilemapper.copyName", m_project->text(selected->name));
        create(copy, trf("history.newTilemap", copy.id));
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("tilemapper.delete")) && selected != nullptr) {
        // Удаление — со всем, что на картах от тайлмапа: сначала вопрос, если что-то есть.
        std::vector<TileLoss> losses = tilemapLosses(*m_project, selected->id, nullptr);
        const std::vector<std::string> maps = tilemapMaps(*m_project, selected->id);
        for (const std::string& map : maps) {
            if (std::none_of(losses.begin(), losses.end(), [&](const TileLoss& loss) { return loss.map == map; })) {
                losses.push_back({map, m_project->mapPath(map), 0, 0, 0}); // карта теряет только тайлмап в списке
            }
        }
        m_tilemapper.pending.reset();
        m_tilemapper.pendingLabel = trf("history.deleteTilemap", selected->id);
        if (losses.empty()) {
            Transaction edit(*m_project, m_tilemapper.pendingLabel, {});
            deleteTilemap(*m_project, edit, selected->id);
            edit.commit(m_history);
        } else {
            m_tilemapper.losses = std::move(losses);
            m_tilemapper.ask = true;
        }
    }
    ImGui::EndDisabled();
    ImGui::Separator();
    if (m_tilemapper.id.empty() && !ids.empty()) {
        m_tilemapper.id = ids.front();
    }
    for (const std::string& id : ids) {
        const data::TilemapDef* tilemap = m_project->tilemaps().find(id);
        const std::string label =
            (tilemap != nullptr ? m_project->text(tilemap->name) : std::string("?")) + " (" + id + ")";
        if (ImGui::Selectable(label.c_str(), id == m_tilemapper.id)) {
            openTilemapper(id);
        }
        if (ImGui::IsItemHovered()) {
            const std::vector<std::string> maps = tilemapMaps(*m_project, id);
            std::string names;
            for (const std::string& map : maps) {
                names += (names.empty() ? "" : ", ") + mapDisplayName(map);
            }
            ImGui::SetTooltip("%s", maps.empty() ? tr("tilemapper.unused") : trf("tilemapper.usedBy", names).c_str());
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Поля тайлмапа и мастер-файлы

void EditorApp::drawTilemapperFields(const data::TilemapDef& tilemap) {
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14.0f);
    // ID — имя файла; смена переписывает ссылки карт (renameTilemap).
    if (m_tilemapper.newId.empty()) {
        m_tilemapper.newId = tilemap.id;
    }
    std::string id;
    if (textField(tr("tilemapper.id"), tilemap.id, id) && id != tilemap.id && !id.empty()) {
        Transaction edit(*m_project, trf("history.renameTilemap", tilemap.id, id), {});
        std::string error;
        if (renameTilemap(*m_project, edit, tilemap.id, id, error)) {
            edit.commit(m_history);
            m_tilemapper.id = id;
        } else {
            edit.cancel();
            showError(error);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("tilemapper.idHint"));
    }
    ImGui::SameLine();
    std::string name;
    if (textField(tr("tilemapper.name"), m_project->text(tilemap.name), name)) {
        Transaction edit(*m_project, trf("history.editTilemap", tilemap.id), {m_project->stringsPath()});
        data::TilemapDef after = tilemap;
        after.name = m_project->setText(tilemap.name, name);
        applyTilemap(*m_project, edit, after);
        edit.commit(m_history);
    }
    ImGui::PopItemWidth();

    // Мастер-файлы: 1–5 изображений assets/tilesets/.
    if (!ImGui::CollapsingHeader(
            trf("tilemapper.images", std::to_string(tilemap.images.size()), std::to_string(data::kMaxMasterImages))
                .c_str(),
            ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    std::optional<data::TilemapDef> after;
    std::string label = trf("history.editTilemap", tilemap.id);
    const int count = static_cast<int>(tilemap.images.size());
    for (int i = 0; i < count; ++i) {
        const data::MasterImage& image = tilemap.images[static_cast<std::size_t>(i)];
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%d.", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        std::string file = image.path;
        if (imageCombo("##file", "assets/tilesets", file, false, false)) {
            after = tilemap;
            after->images[static_cast<std::size_t>(i)].path = file;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
        int value = 0;
        if (intField(tr("tilemapper.margin"), image.margin, value)) {
            after = tilemap;
            after->images[static_cast<std::size_t>(i)].margin = std::clamp(value, 0, data::kMaxImageMargin);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.5f);
        if (intField(tr("tilemapper.spacing"), image.spacing, value)) {
            after = tilemap;
            after->images[static_cast<std::size_t>(i)].spacing = std::clamp(value, 0, data::kMaxImageMargin);
        }
        ImGui::SameLine();
        // Порядок: номера мастер-файлов в ячейках меняются местами.
        const auto swap = [&](int other) {
            after = tilemap;
            std::swap(after->images[static_cast<std::size_t>(i)], after->images[static_cast<std::size_t>(other)]);
            remapImages(*after, [&](int index) { return index == i ? other : index == other ? i : index; });
        };
        if (ImGui::ArrowButton("##up", ImGuiDir_Up) && i > 0) {
            swap(i - 1);
        }
        ImGui::SameLine();
        if (ImGui::ArrowButton("##down", ImGuiDir_Down) && i + 1 < count) {
            swap(i + 1);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(count <= 1);
        if (ImGui::Button(tr("tilemapper.removeImage"))) {
            after = tilemap;
            after->images.erase(after->images.begin() + i);
            remapImages(*after, [&](int index) { return index == i ? -1 : index > i ? index - 1 : index; });
            label = trf("history.removeMasterImage", image.path);
        }
        ImGui::EndDisabled();
        bool loading = false;
        if (const data::LoadResult<render::Texture> texture = textureFor(image.path, &loading); texture) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", trf("tilemapper.imageGrid",
                                          std::to_string(data::masterColumns(image, texture.value->width)),
                                          std::to_string(data::masterRows(image, texture.value->height)))
                                          .c_str());
        } else if (loading) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("image.loading"));
        } else {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.45f, 1.0f), "%s", tr("tilemapper.imageMissing"));
        }
        ImGui::PopID();
    }
    if (count < data::kMaxMasterImages) {
        std::string file;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        if (imageCombo(tr("tilemapper.addImage"), "assets/tilesets", file, false, false) && !file.empty()) {
            after = tilemap;
            after->images.push_back({file, 0, 0});
        }
    }
    if (after) {
        commitTilemap(*after, label);
    }
}

// ---------------------------------------------------------------------------------------------
// Разделы

void EditorApp::drawTilemapperSection(const data::TilemapDef& tilemap) {
    const MasterSet masters = masterSet(tilemap);
    ImGui::Separator();
    // Режим раздела: вставка из мастер-файла или кисти свойств.
    int mode = m_tilemapper.properties ? 1 : 0;
    ImGui::RadioButton(tr("tilemapper.modeInsert"), &mode, 0);
    ImGui::SameLine();
    ImGui::RadioButton(tr("tilemapper.modeProps"), &mode, 1);
    m_tilemapper.properties = mode == 1;
    if (m_tilemapper.properties) {
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        drawPropsBrushes();
    }
    if (!ImGui::BeginTabBar("sections")) {
        return;
    }
    const auto tab = [&](const char* key, int section, auto&& body) {
        const ImGuiTabItemFlags flags = m_tilemapper.selectSection && m_tilemapper.section == section
                                            ? ImGuiTabItemFlags_SetSelected
                                            : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem(tr(key), nullptr, flags)) {
            if (m_tilemapper.section != section && !m_tilemapper.selectSection) {
                m_tilemapper.section = section;
                m_tilemapper.column = 0;
                m_tilemapper.row = 0;
                m_tilemapper.frame = -1;
                m_tilemapper.selectWidth = 1;
                m_tilemapper.selectHeight = 1;
            }
            body();
            ImGui::EndTabItem();
        }
    };
    tab("tilemapper.tilesets", 0, [&] { drawTilesetSection(tilemap, masters); });
    tab("tilemapper.autotiles", 1, [&] { drawAutotileSection(tilemap, masters); });
    tab("tilemapper.anitiles", 2, [&] { drawAnitileSection(tilemap, masters); });
    tab("tilemapper.shadowtiles", 3, [&] { drawShadowtileSection(tilemap, masters); });
    m_tilemapper.selectSection = false;
    ImGui::EndTabBar();
}

void EditorApp::drawPropsBrushes() {
    int brush = static_cast<int>(m_tilemapper.brush);
    ImGui::RadioButton(tr("palette.brushPassage"), &brush, static_cast<int>(TileBrush::Passage));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushSides"), &brush, static_cast<int>(TileBrush::Sides));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushTerrain"), &brush, static_cast<int>(TileBrush::Terrain));
    ImGui::SameLine();
    ImGui::RadioButton(tr("palette.brushSelect"), &brush, static_cast<int>(TileBrush::Select));
    m_tilemapper.brush = static_cast<TileBrush>(brush);
    switch (m_tilemapper.brush) {
    case TileBrush::Passage:
        hintWrapped(tr("palette.passageHint")); // строкой ниже кистей: справа от них подсказке тесно
        break;
    case TileBrush::Sides:
        hintWrapped(tr("palette.sidesHint")); // строкой ниже кистей: справа от них подсказке тесно
        break;
    case TileBrush::Terrain:
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        ImGui::InputInt(tr("palette.terrainValue"), &m_tilemapper.brushTerrain);
        m_tilemapper.brushTerrain = std::clamp(m_tilemapper.brushTerrain, 0, 255);
        break;
    case TileBrush::Select:
        break;
    }
}

bool EditorApp::drawTileProps(data::TileProps& props) {
    bool changed = false;
    // Свои ID: надписи — те же, что у кистей («conflicting ID» в ImGui).
    ImGui::PushID("tileProps");
    ImGui::PushItemWidth(ImGui::GetFontSize() * 9.0f);
    const int passage = passageIndex(props.passage);
    const std::string current = std::string("palette.") + kPassages[passage];
    if (ImGui::BeginCombo(tr("palette.passage"), tr(current.c_str()))) {
        for (int i = 0; i < 3; ++i) {
            const std::string key = std::string("palette.") + kPassages[i];
            if (ImGui::Selectable(tr(key.c_str()), i == passage) && i != passage) {
                props.passage = passageOf(i);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::TextUnformatted(tr("palette.sides"));
    constexpr data::Direction kSides[] = {data::Direction::Up, data::Direction::Down, data::Direction::Left,
                                          data::Direction::Right};
    for (const data::Direction side : kSides) {
        ImGui::SameLine();
        bool blocked = (props.blockedSides & data::sideBit(side)) != 0;
        const std::string key = std::string("value.direction.") + data::directionName(side);
        if (ImGui::Checkbox(tr(key.c_str()), &blocked)) {
            props.blockedSides = blocked ? static_cast<data::SideMask>(props.blockedSides | data::sideBit(side))
                                         : static_cast<data::SideMask>(props.blockedSides & ~data::sideBit(side));
            changed = true;
        }
    }
    int value = 0;
    if (intField(tr("palette.terrain"), props.terrainTag, value)) {
        props.terrainTag = std::clamp(value, 0, 255);
        changed = true;
    }
    // Свет тайла (M13d): источник у каждой клетки карты с этим тайлом; у анитайла яркость мерцает по кадру.
    changed = lightFields(props.light, "light.tileHint") || changed;
    ImGui::PopItemWidth();
    ImGui::PopID();
    return changed;
}

namespace {

// Кисть свойств по ячейке: props — свойства ячейки, fraction — место щелчка внутри (для сторон). passage —
// проходимость мазка: -1 — ещё нет, тогда первая ячейка мазка берёт следующую по кругу (проходим → стена →
// над персонажами → проходим), а остальные — ту же. true — изменились.
bool applyBrush(data::TileProps& props, int brush, int& passage, int terrain, ImVec2 fraction, bool click) {
    switch (brush) {
    case 0: { // проходимость
        if (passage < 0) {
            passage = (passageIndex(props.passage) + 1) % 3;
        }
        const data::Passage value = passageOf(passage);
        if (props.passage == value) {
            return false;
        }
        props.passage = value;
        return true;
    }
    case 1: { // стороны: ближайшая к точке щелчка
        if (!click) {
            return false;
        }
        const float distances[] = {1.0f - fraction.y, fraction.x, 1.0f - fraction.x,
                                   fraction.y}; // down, left, right, up
        const auto side = static_cast<data::Direction>(std::min_element(std::begin(distances), std::end(distances)) -
                                                       std::begin(distances));
        props.blockedSides = static_cast<data::SideMask>(props.blockedSides ^ data::sideBit(side));
        return true;
    }
    case 2:
        if (props.terrainTag == terrain) {
            return false;
        }
        props.terrainTag = terrain;
        return true;
    default:
        return false;
    }
}

// Палитра раздела в режиме «Свойства»: кисть по ячейкам, мазок — один шаг истории. propsAt(after, c, r) —
// свойства ячейки в рабочей копии (nullptr — пусто). brush: 0 — проходимость, 1 — стороны, 2 — terrain-тег,
// 3 — выбор (не красит); passage — проходимость мазка (applyBrush).
template <class PropsAt>
void paintProps(const data::TilemapDef& tilemap, const GridState& grid, PropsAt&& propsAt, int brush, int& passage,
                int terrain, Transaction& stroke, std::set<std::pair<int, int>>& cells,
                const std::function<void(const data::TilemapDef&)>& commit, const std::function<Transaction()>& begin) {
    if (!grid.hovered || brush == 3) {
        return;
    }
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (click && !stroke.active()) {
        stroke = begin();
        cells.clear();
        passage = -1;
    }
    if (!stroke.active() || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        return;
    }
    // Стороны — только щелчком; остальные кисти — по каждой новой ячейке мазка.
    if (!click && (brush == 1 || !cells.insert({grid.column, grid.row}).second)) {
        return;
    }
    if (click) {
        cells.insert({grid.column, grid.row});
    }
    data::TilemapDef after = tilemap;
    data::TileProps* props = propsAt(after, grid.column, grid.row);
    if (props != nullptr && applyBrush(*props, brush, passage, terrain, grid.fraction, click)) {
        commit(after);
    }
}

} // namespace

void EditorApp::drawTilesetSection(const data::TilemapDef& tilemap, const MasterSet& masters) {
    TilemapperState& state = m_tilemapper;
    const std::string label = trf("history.editTilemap", tilemap.id);
    // Тайлсеты — вкладками; «+» — новый.
    if (tilemap.tileset(state.tileset) == nullptr && !tilemap.tilesets.empty()) {
        state.tileset = tilemap.tilesets.front().id;
    }
    if (ImGui::BeginTabBar("tilesets", ImGuiTabBarFlags_FittingPolicyScroll)) {
        for (const data::TilesetDef& tileset : tilemap.tilesets) {
            const std::string name = m_project->text(tileset.name) + "###ts" + std::to_string(tileset.id);
            if (ImGui::BeginTabItem(name.c_str())) {
                if (state.tileset != tileset.id) {
                    state.tileset = tileset.id;
                    state.column = 0;
                    state.row = 0;
                }
                ImGui::EndTabItem();
            }
        }
        if (static_cast<int>(tilemap.tilesets.size()) < data::kMaxTilemapTilesets &&
            ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing)) {
            data::TilemapDef after = tilemap;
            data::TilesetDef tileset;
            tileset.id = freeId(tilemap.tilesets, data::kMaxTilemapTilesets);
            tileset.name = trf("tilemapper.tilesetName", std::to_string(tileset.id));
            tileset.resize(8, 8);
            state.tileset = tileset.id;
            after.tilesets.push_back(std::move(tileset));
            commitTilemap(after, trf("history.newTileset", tilemap.id));
        }
        ImGui::EndTabBar();
    }
    const data::TilesetDef* tileset = tilemap.tileset(state.tileset);
    if (tileset == nullptr) {
        textWrapped(tr("tilemapper.noTilesets"));
        return;
    }
    // Поля тайлсета.
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    std::string name;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    if (textField(tr("tilemapper.tilesetField"), m_project->text(tileset->name), name)) {
        data::TilemapDef after = tilemap;
        Transaction edit(*m_project, label, {m_project->stringsPath()});
        after.tileset(state.tileset)->name = m_project->setText(tileset->name, name);
        applyTilemap(*m_project, edit, after);
        edit.commit(m_history);
    }
    ImGui::SameLine();
    int value = 0;
    if (intField(tr("tilemapper.columns"), tileset->columns, value)) {
        data::TilemapDef after = tilemap;
        after.tileset(state.tileset)->resize(std::clamp(value, 1, data::kMaxPaletteSide), tileset->rows);
        commitTilemap(after, trf("history.resizePalette", tilemap.id));
    }
    ImGui::SameLine();
    if (intField(tr("tilemapper.rows"), tileset->rows, value)) {
        data::TilemapDef after = tilemap;
        after.tileset(state.tileset)->resize(tileset->columns, std::clamp(value, 1, data::kMaxPaletteSide));
        commitTilemap(after, trf("history.resizePalette", tilemap.id));
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (ImGui::Button(tr("tilemapper.fill")) && masters.has(state.image)) {
        // Весь мастер-файл — в палитру той же раскладкой (палитра растёт до размера сетки файла, до 64×64).
        const render::Texture& texture = masters.textures[static_cast<std::size_t>(state.image)];
        const data::MasterImage& image = masters.images[static_cast<std::size_t>(state.image)];
        const int columns = std::min(data::masterColumns(image, texture.width), data::kMaxPaletteSide);
        const int rows = std::min(data::masterRows(image, texture.height), data::kMaxPaletteSide);
        data::TilemapDef after = tilemap;
        data::TilesetDef& target = *after.tileset(state.tileset);
        target.resize(std::max(target.columns, columns), std::max(target.rows, rows));
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                data::PaletteCell& cell =
                    target.cells[(static_cast<std::size_t>(row) * static_cast<std::size_t>(target.columns)) +
                                 static_cast<std::size_t>(column)];
                cell = {true, {state.image, column, row}, {}};
            }
        }
        commitTilemap(after, trf("history.fillTileset", tilemap.id));
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tr("tilemapper.fillHint"));
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("tilemapper.deleteTileset"))) {
        data::TilemapDef after = tilemap;
        std::erase_if(after.tilesets, [&](const data::TilesetDef& item) { return item.id == state.tileset; });
        commitTilemap(after, trf("history.deleteTileset", tilemap.id));
    }

    state.column = std::clamp(state.column, 0, tileset->columns - 1);
    state.row = std::clamp(state.row, 0, tileset->rows - 1);
    const int tilesetId = state.tileset;
    const float cell = static_cast<float>(data::kTileSize);
    // Палитра слева, мастер-файл справа.
    const float half = paletteWidth();
    const float sectionSize = sectionHeight();
    ImGui::BeginChild("palette", ImVec2(half, sectionSize), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const GridState grid = drawGrid("grid", tileset->columns, tileset->rows, cell,
                                    [&](ImDrawList& list, int column, int row, ImVec2 a, ImVec2 b) {
                                        const data::PaletteCell* paletteCell = tileset->cell(column, row);
                                        if (paletteCell == nullptr) {
                                            return;
                                        }
                                        masters.draw(list, paletteCell->src, a, b);
                                        if (state.properties) {
                                            drawPropsBadge(list, paletteCell->props, a, b);
                                        }
                                    });
    outline(grid, state.column, state.row, 1, 1, IM_COL32(255, 230, 90, 255), 2.5f);
    if (state.properties) {
        paintProps(
            tilemap, grid,
            [&](data::TilemapDef& after, int column, int row) -> data::TileProps* {
                data::PaletteCell* paletteCell = after.tileset(tilesetId)->at(column, row);
                return paletteCell != nullptr && paletteCell->filled ? &paletteCell->props : nullptr;
            },
            static_cast<int>(state.brush), state.brushPassage, state.brushTerrain, state.stroke, state.strokeCells,
            [&](const data::TilemapDef& after) { commitTilemap(after, label); },
            [&] { return Transaction(*m_project, trf("history.tileProps", tilemap.id), {}); });
    }
    if (grid.hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (!state.properties || state.brush == TileBrush::Select)) {
            state.column = grid.column;
            state.row = grid.row;
        }
        if (const data::PaletteCell* paletteCell = tileset->cell(grid.column, grid.row)) {
            ImGui::SetTooltip("%s",
                              trf("tilemapper.cellTooltip", std::to_string(grid.column), std::to_string(grid.row),
                                  std::to_string(paletteCell->src.image + 1), std::to_string(paletteCell->src.column),
                                  std::to_string(paletteCell->src.row), tr(passageKey(paletteCell->props.passage)),
                                  std::to_string(paletteCell->props.terrainTag))
                                  .c_str());
        }
        // Правый щелчок — очистить ячейку.
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && tileset->cell(grid.column, grid.row) != nullptr) {
            data::TilemapDef after = tilemap;
            *after.tileset(tilesetId)->at(grid.column, grid.row) = {};
            commitTilemap(after, trf("history.clearCell", tilemap.id));
        }
    }
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Delete, false) &&
        tileset->cell(state.column, state.row) != nullptr) {
        data::TilemapDef after = tilemap;
        *after.tileset(tilesetId)->at(state.column, state.row) = {};
        commitTilemap(after, trf("history.clearCell", tilemap.id));
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("master", ImVec2(masterWidth(), sectionSize), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    if (const data::PaletteCell* selected = tileset->cell(state.column, state.row)) {
        // Поля выбранной ячейки — над мастер-файлом.
        ImGui::TextUnformatted(trf("tilemapper.cellFields", std::to_string(state.column), std::to_string(state.row),
                                   std::to_string(selected->src.image + 1), std::to_string(selected->src.column),
                                   std::to_string(selected->src.row))
                                   .c_str());
        data::TileProps props = selected->props;
        if (drawTileProps(props)) {
            data::TilemapDef after = tilemap;
            after.tileset(tilesetId)->at(state.column, state.row)->props = props;
            commitTilemap(after, trf("history.tileProps", tilemap.id));
        }
    } else {
        hintWrapped(trf("tilemapper.cellEmpty", std::to_string(state.column), std::to_string(state.row)).c_str());
    }
    ImGui::Separator();
    if (const std::optional<MasterPick> pick = drawMasterImage(tilemap, masters, true, {})) {
        // Ячейка или рамка — в палитру с выбранной ячейки; выбор переходит дальше.
        data::TilemapDef after = tilemap;
        data::TilesetDef& target = *after.tileset(tilesetId);
        const int fromColumn = std::min(pick->first.column, pick->last.column);
        const int fromRow = std::min(pick->first.row, pick->last.row);
        const int width = std::abs(pick->last.column - pick->first.column) + 1;
        const int height = std::abs(pick->last.row - pick->first.row) + 1;
        for (int dy = 0; dy < height; ++dy) {
            for (int dx = 0; dx < width; ++dx) {
                const int column = state.column + dx;
                const int row = state.row + dy;
                if (data::PaletteCell* paletteCell = target.at(column, row)) {
                    *paletteCell = {true, {pick->first.image, fromColumn + dx, fromRow + dy}, {}};
                }
            }
        }
        commitTilemap(after, trf("history.placeTile", tilemap.id));
        if (width == 1 && height == 1) {
            if (++state.column >= tileset->columns) {
                state.column = 0;
                state.row = std::min(state.row + 1, tileset->rows - 1);
            }
        }
    }
    ImGui::EndChild();
}

std::optional<EditorApp::MasterPick>
EditorApp::drawMasterImage(const data::TilemapDef& tilemap, const MasterSet& masters, bool rect,
                           const std::function<ImU32(int column, int row)>& highlight) {
    TilemapperState& state = m_tilemapper;
    state.image = std::clamp(state.image, 0, std::max(0, static_cast<int>(tilemap.images.size()) - 1));
    if (ImGui::BeginTabBar("images")) {
        for (std::size_t i = 0; i < tilemap.images.size(); ++i) {
            const std::string label =
                std::to_string(i + 1) + ". " + tilemap.images[i].path + "###img" + std::to_string(i);
            if (ImGui::BeginTabItem(label.c_str())) {
                state.image = static_cast<int>(i);
                ImGui::EndTabItem();
            }
        }
        ImGui::EndTabBar();
    }
    if (masters.isLoading(state.image)) {
        drawLoadingFrame(ImVec2(std::max(32.0f, ImGui::GetContentRegionAvail().x), ImGui::GetFontSize() * 10.0f),
                         tr("image.loading"));
        return std::nullopt;
    }
    if (!masters.has(state.image)) {
        ImGui::TextDisabled("%s", tr("tilemapper.imageMissing"));
        return std::nullopt;
    }
    const render::Texture& texture = masters.textures[static_cast<std::size_t>(state.image)];
    const data::MasterImage& image = masters.images[static_cast<std::size_t>(state.image)];
    const int columns = data::masterColumns(image, texture.width);
    const int rows = data::masterRows(image, texture.height);
    if (columns <= 0 || rows <= 0) {
        ImGui::TextDisabled("%s", tr("tilemapper.imageTooSmall"));
        return std::nullopt;
    }
    hintWrapped(tr(rect ? "tilemapper.pickRectHint" : "tilemapper.pickHint"));
    // Мастер-файл — не ниже четырёх ячеек: поля ячейки над ним прокручиваются вместе с ним.
    const float imageHeight = std::max(ImGui::GetContentRegionAvail().y, static_cast<float>(data::kTileSize) * 4.0f);
    ImGui::BeginChild("image", ImVec2(0.0f, imageHeight), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const int imageIndex = state.image;
    const GridState grid = drawGrid("grid", columns, rows, static_cast<float>(data::kTileSize),
                                    [&](ImDrawList& list, int column, int row, ImVec2 a, ImVec2 b) {
                                        masters.draw(list, {imageIndex, column, row}, a, b);
                                        if (highlight) {
                                            if (const ImU32 color = highlight(column, row); color != 0) {
                                                list.AddRectFilled(a, b, color);
                                            }
                                        }
                                    });
    std::optional<MasterPick> picked;
    if (grid.hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            state.drag = data::ImageCell{imageIndex, grid.column, grid.row};
        }
        ImGui::SetTooltip("%s", trf("tilemapper.masterTooltip", std::to_string(imageIndex + 1),
                                    std::to_string(grid.column), std::to_string(grid.row))
                                    .c_str());
    }
    if (state.drag && state.drag->image == imageIndex) {
        const int column = grid.hovered ? grid.column : state.drag->column;
        const int row = grid.hovered ? grid.row : state.drag->row;
        const int lastColumn = rect ? column : state.drag->column;
        const int lastRow = rect ? row : state.drag->row;
        outline(grid, std::min(state.drag->column, lastColumn), std::min(state.drag->row, lastRow),
                std::abs(lastColumn - state.drag->column) + 1, std::abs(lastRow - state.drag->row) + 1,
                IM_COL32(255, 230, 90, 255), 2.0f);
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            picked = MasterPick{*state.drag, {imageIndex, lastColumn, lastRow}, ImGui::GetIO().KeyShift};
            state.drag.reset();
        }
    } else if (grid.hovered) {
        outline(grid, grid.column, grid.row, 1, 1, IM_COL32(255, 255, 255, 200), 1.5f);
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !picked) {
        state.drag.reset();
    }
    ImGui::EndChild();
    return picked;
}

void EditorApp::drawAutotileSection(const data::TilemapDef& tilemap, const MasterSet& masters) {
    TilemapperState& state = m_tilemapper;
    const data::PaletteSize palette = tilemap.autotilePalette;
    const std::string label = trf("history.editTilemap", tilemap.id);
    // Размер палитры (не больше 64 ячеек): автотайлы за новым краем удаляются (с вопросом, если нарисованы).
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    int value = 0;
    const auto resize = [&](int columns, int rows) {
        data::TilemapDef after = tilemap;
        after.autotilePalette = {columns, rows};
        std::erase_if(after.autotiles,
                      [&](const data::AutotileDef& item) { return item.x >= columns || item.y >= rows; });
        commitTilemap(after, trf("history.resizePalette", tilemap.id));
    };
    if (intField(tr("tilemapper.columns"), palette.columns, value)) {
        const int columns = std::clamp(value, 1, data::kMaxTilemapAutotiles);
        resize(columns, std::min(palette.rows, data::kMaxTilemapAutotiles / columns));
    }
    ImGui::SameLine();
    if (intField(tr("tilemapper.rows"), palette.rows, value)) {
        const int rows = std::clamp(value, 1, data::kMaxTilemapAutotiles);
        resize(std::min(palette.columns, data::kMaxTilemapAutotiles / rows), rows);
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("tilemapper.itemCount", std::to_string(tilemap.autotiles.size()),
                                  std::to_string(data::kMaxTilemapAutotiles))
                                  .c_str());
    state.column = std::clamp(state.column, 0, palette.columns - 1);
    state.row = std::clamp(state.row, 0, palette.rows - 1);
    const int column = state.column;
    const int row = state.row;
    const float cell = static_cast<float>(data::kTileSize);
    const float half = paletteWidth();
    const float sectionSize = sectionHeight();
    ImGui::BeginChild("palette", ImVec2(half, sectionSize), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const GridState grid =
        drawGrid("grid", palette.columns, palette.rows, cell, [&](ImDrawList& list, int c, int r, ImVec2 a, ImVec2 b) {
            if (const data::AutotileDef* autotile = itemAt(tilemap.autotiles, c, r)) {
                masters.drawAutotileIcon(
                    list, *autotile, anim::animationFrame(autotile->frames, autotile->frameTime, m_time), a, b.x - a.x);
                if (state.properties) {
                    drawPropsBadge(list, autotile->props, a, b);
                }
                if (autotile->shadow) {
                    drawShadowBadge(list, a, b); // отбрасывает тень (ещё штрих M13d)
                }
            }
        });
    outline(grid, column, row, 1, 1, IM_COL32(255, 230, 90, 255), 2.5f);
    if (state.properties) {
        paintProps(
            tilemap, grid,
            [&](data::TilemapDef& after, int c, int r) -> data::TileProps* {
                data::AutotileDef* autotile = itemAt(after.autotiles, c, r);
                return autotile != nullptr ? &autotile->props : nullptr;
            },
            static_cast<int>(state.brush), state.brushPassage, state.brushTerrain, state.stroke, state.strokeCells,
            [&](const data::TilemapDef& after) { commitTilemap(after, label); },
            [&] { return Transaction(*m_project, trf("history.tileProps", tilemap.id), {}); });
    }
    if (grid.hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (!state.properties || state.brush == TileBrush::Select)) {
            state.column = grid.column;
            state.row = grid.row;
        }
        if (const data::AutotileDef* autotile = itemAt(tilemap.autotiles, grid.column, grid.row)) {
            ImGui::SetTooltip("%s", trf("tilemapper.itemTooltip", m_project->text(autotile->name),
                                        std::to_string(autotile->id), tr(passageKey(autotile->props.passage)),
                                        std::to_string(autotile->props.terrainTag))
                                        .c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                data::TilemapDef after = tilemap;
                std::erase_if(after.autotiles, [&](const data::AutotileDef& item) { return item.id == autotile->id; });
                commitTilemap(after, trf("history.deleteAutotile", tilemap.id));
            }
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("master", ImVec2(masterWidth(), sectionSize), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const data::AutotileDef* selected = itemAt(tilemap.autotiles, column, row);
    if (selected != nullptr) {
        const int id = selected->id;
        ImGui::PushItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::TextUnformatted(trf("tilemapper.autotileFields", std::to_string(id),
                                   std::to_string(selected->src.image + 1), std::to_string(selected->src.column),
                                   std::to_string(selected->src.row))
                                   .c_str());
        std::string name;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (textField(tr("tilemapper.itemName"), m_project->text(selected->name), name)) {
            data::TilemapDef after = tilemap;
            Transaction edit(*m_project, label, {m_project->stringsPath()});
            after.autotile(id)->name = m_project->setText(selected->name, name);
            applyTilemap(*m_project, edit, after);
            edit.commit(m_history);
        }
        ImGui::SameLine();
        if (intField(tr("autotile.frames"), selected->frames, value)) {
            data::TilemapDef after = tilemap;
            after.autotile(id)->frames = std::clamp(value, 1, data::kMaxAutotileFrames);
            commitTilemap(after, label);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selected->frames <= 1);
        if (intField(tr("autotile.frameTime"), selected->frameTime, value)) {
            data::TilemapDef after = tilemap;
            after.autotile(id)->frameTime = std::clamp(value, 1, data::kMaxFrameTime);
            commitTilemap(after, label);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("tilemapper.deleteItem"))) {
            data::TilemapDef after = tilemap;
            std::erase_if(after.autotiles, [&](const data::AutotileDef& item) { return item.id == id; });
            commitTilemap(after, trf("history.deleteAutotile", tilemap.id));
        }
        ImGui::PopItemWidth();
        // Тень (ещё штрих M13d): клетка автотайла с тенью рисуется с персонажами по нижнему краю, как тенетайл 1 × 1.
        bool shadow = selected->shadow;
        if (ImGui::Checkbox(tr("tilemapper.castsShadow"), &shadow)) {
            data::TilemapDef after = tilemap;
            after.autotile(id)->shadow = shadow;
            commitTilemap(after, trf("history.tileShadow", tilemap.id));
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("tilemapper.autotileShadowHint"));
        }
        data::TileProps props = selected->props;
        if (drawTileProps(props)) {
            data::TilemapDef after = tilemap;
            after.autotile(id)->props = props;
            commitTilemap(after, trf("history.tileProps", tilemap.id));
        }
        // Предпросмотр форм на подложке.
        std::vector<int> cells;
        for (const char* shapeRow : kPreviewShape) {
            for (int x = 0; x < kPreviewWidth; ++x) {
                cells.push_back(shapeRow[x] == '#' ? 1 : 0);
            }
        }
        ImGui::TextDisabled("%s", tr("autotile.preview"));
        const float previewCell = 24.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 size(previewCell * static_cast<float>(kPreviewWidth),
                          previewCell * static_cast<float>(kPreviewHeight));
        ImGui::Dummy(size);
        ImDrawList& list = *ImGui::GetWindowDrawList();
        list.AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), IM_COL32(60, 90, 60, 255));
        drawAutotilePreview(list, masters, *selected, cells, kPreviewWidth, kPreviewHeight, at, previewCell, m_time);
    } else {
        textWrapped(trf("tilemapper.autotileEmpty", std::to_string(column), std::to_string(row)).c_str());
    }
    ImGui::Separator();
    // Мастер-файл: блоки автотайлов этого файла (выбранный — со всеми кадрами).
    const int imageIndex = std::clamp(state.image, 0, std::max(0, static_cast<int>(tilemap.images.size()) - 1));
    const auto covers = [&](const data::AutotileDef& autotile, int c, int r) {
        return autotile.src.image == imageIndex && r >= autotile.src.row &&
               r < autotile.src.row + data::kAutotileBlockRows && c >= autotile.src.column &&
               c < autotile.src.column + data::kAutotileBlockColumns * autotile.frames;
    };
    const std::optional<MasterPick> pick = drawMasterImage(tilemap, masters, false, [&](int c, int r) -> ImU32 {
        if (selected != nullptr && covers(*selected, c, r)) {
            return IM_COL32(255, 230, 90, 70);
        }
        for (const data::AutotileDef& autotile : tilemap.autotiles) {
            if (covers(autotile, c, r)) {
                return IM_COL32(120, 180, 255, 50);
            }
        }
        return 0;
    });
    if (pick) {
        // Щелчок — левый верхний тайл блока выбранного автотайла (нет — новый в выбранной ячейке палитры).
        data::TilemapDef after = tilemap;
        data::AutotileDef* target = itemAt(after.autotiles, column, row);
        if (target == nullptr) {
            const int id = freeId(tilemap.autotiles, data::kMaxTilemapItemId);
            if (id == 0 || static_cast<int>(tilemap.autotiles.size()) >= data::kMaxTilemapAutotiles) {
                showError(tr("tilemapper.paletteFull"));
                ImGui::EndChild();
                return;
            }
            data::AutotileDef autotile;
            autotile.id = id;
            autotile.x = column;
            autotile.y = row;
            autotile.name = trf("tilemapper.autotileName", std::to_string(id));
            after.autotiles.push_back(std::move(autotile));
            target = &after.autotiles.back();
        }
        target->src = pick->first;
        commitTilemap(after, trf("history.placeAutotile", tilemap.id));
    }
    ImGui::EndChild();
}

void EditorApp::drawAnitileSection(const data::TilemapDef& tilemap, const MasterSet& masters) {
    TilemapperState& state = m_tilemapper;
    const data::PaletteSize palette = tilemap.anitilePalette;
    const std::string label = trf("history.editTilemap", tilemap.id);
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    int value = 0;
    const auto resize = [&](int columns, int rows) {
        data::TilemapDef after = tilemap;
        after.anitilePalette = {columns, rows};
        std::erase_if(after.anitiles,
                      [&](const data::AnitileDef& item) { return item.x >= columns || item.y >= rows; });
        commitTilemap(after, trf("history.resizePalette", tilemap.id));
    };
    if (intField(tr("tilemapper.columns"), palette.columns, value)) {
        const int columns = std::clamp(value, 1, data::kMaxTilemapAnitiles);
        resize(columns, std::min(palette.rows, data::kMaxTilemapAnitiles / columns));
    }
    ImGui::SameLine();
    if (intField(tr("tilemapper.rows"), palette.rows, value)) {
        const int rows = std::clamp(value, 1, data::kMaxTilemapAnitiles);
        resize(std::min(palette.columns, data::kMaxTilemapAnitiles / rows), rows);
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", trf("tilemapper.itemCount", std::to_string(tilemap.anitiles.size()),
                                  std::to_string(data::kMaxTilemapAnitiles))
                                  .c_str());
    state.column = std::clamp(state.column, 0, palette.columns - 1);
    state.row = std::clamp(state.row, 0, palette.rows - 1);
    const int column = state.column;
    const int row = state.row;
    const float cell = static_cast<float>(data::kTileSize);
    const float half = paletteWidth();
    const float sectionSize = sectionHeight();
    ImGui::BeginChild("palette", ImVec2(half, sectionSize), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const GridState grid =
        drawGrid("grid", palette.columns, palette.rows, cell, [&](ImDrawList& list, int c, int r, ImVec2 a, ImVec2 b) {
            if (const data::AnitileDef* anitile = itemAt(tilemap.anitiles, c, r)) {
                masters.drawAnitile(
                    list, *anitile,
                    anim::animationFrame(static_cast<int>(anitile->frames.size()), anitile->frameTime, m_time), a,
                    b.x - a.x);
                if (state.properties) {
                    drawPropsBadge(list, anitile->props, a, b);
                }
                if (anitile->shadow) {
                    drawShadowBadge(list, a, b); // отбрасывает тень (последние штрихи M13d)
                }
            }
        });
    outline(grid, column, row, 1, 1, IM_COL32(255, 230, 90, 255), 2.5f);
    if (state.properties) {
        paintProps(
            tilemap, grid,
            [&](data::TilemapDef& after, int c, int r) -> data::TileProps* {
                data::AnitileDef* anitile = itemAt(after.anitiles, c, r);
                return anitile != nullptr ? &anitile->props : nullptr;
            },
            static_cast<int>(state.brush), state.brushPassage, state.brushTerrain, state.stroke, state.strokeCells,
            [&](const data::TilemapDef& after) { commitTilemap(after, label); },
            [&] { return Transaction(*m_project, trf("history.tileProps", tilemap.id), {}); });
    }
    if (grid.hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && (!state.properties || state.brush == TileBrush::Select)) {
            if (state.column != grid.column || state.row != grid.row) {
                state.frame = -1;
            }
            state.column = grid.column;
            state.row = grid.row;
        }
        if (const data::AnitileDef* anitile = itemAt(tilemap.anitiles, grid.column, grid.row)) {
            ImGui::SetTooltip("%s",
                              trf("tilemapper.itemTooltip", m_project->text(anitile->name), std::to_string(anitile->id),
                                  tr(passageKey(anitile->props.passage)), std::to_string(anitile->props.terrainTag))
                                  .c_str());
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
                data::TilemapDef after = tilemap;
                std::erase_if(after.anitiles, [&](const data::AnitileDef& item) { return item.id == anitile->id; });
                commitTilemap(after, trf("history.deleteAnitile", tilemap.id));
            }
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("master", ImVec2(masterWidth(), sectionSize), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const data::AnitileDef* selected = itemAt(tilemap.anitiles, column, row);
    if (selected != nullptr) {
        const int id = selected->id;
        const auto frames = static_cast<int>(selected->frames.size());
        state.frame = std::min(state.frame, frames - 1);
        ImGui::PushItemWidth(ImGui::GetFontSize() * 8.0f);
        ImGui::TextUnformatted(trf("tilemapper.anitileFields", std::to_string(id), std::to_string(frames),
                                   std::to_string(data::kMaxAnitileFrames))
                                   .c_str());
        std::string name;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (textField(tr("tilemapper.itemName"), m_project->text(selected->name), name)) {
            data::TilemapDef after = tilemap;
            Transaction edit(*m_project, label, {m_project->stringsPath()});
            after.anitile(id)->name = m_project->setText(selected->name, name);
            applyTilemap(*m_project, edit, after);
            edit.commit(m_history);
        }
        ImGui::SameLine();
        if (intField(tr("autotile.frameTime"), selected->frameTime, value)) {
            data::TilemapDef after = tilemap;
            after.anitile(id)->frameTime = std::clamp(value, 1, data::kMaxFrameTime);
            commitTilemap(after, label);
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("tilemapper.deleteItem"))) {
            data::TilemapDef after = tilemap;
            std::erase_if(after.anitiles, [&](const data::AnitileDef& item) { return item.id == id; });
            commitTilemap(after, trf("history.deleteAnitile", tilemap.id));
        }
        ImGui::PopItemWidth();
        // Тень (последние штрихи M13d): анитайл с тенью рисуется с персонажами по основанию, как тенетайл 1 × 1.
        bool shadow = selected->shadow;
        if (ImGui::Checkbox(tr("tilemapper.castsShadow"), &shadow)) {
            data::TilemapDef after = tilemap;
            after.anitile(id)->shadow = shadow;
            commitTilemap(after, trf("history.tileShadow", tilemap.id));
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("tilemapper.anitileShadowHint"));
        }
        data::TileProps props = selected->props;
        if (drawTileProps(props)) {
            data::TilemapDef after = tilemap;
            after.anitile(id)->props = props;
            commitTilemap(after, trf("history.tileProps", tilemap.id));
        }
        // Лента кадров: щелчок — выбрать, перетаскивание — переставить; предпросмотр крутится сразу.
        hintWrapped(tr("tilemapper.framesHint"));
        const float thumb = static_cast<float>(data::kTileSize);
        ImDrawList& list = *ImGui::GetWindowDrawList();
        const ImVec2 previewAt = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(thumb * 1.5f, thumb * 1.5f));
        list.AddRectFilled(previewAt, ImVec2(previewAt.x + thumb * 1.5f, previewAt.y + thumb * 1.5f),
                           IM_COL32(20, 20, 24, 255));
        masters.drawAnitile(list, *selected, anim::animationFrame(frames, selected->frameTime, m_time), previewAt,
                            thumb * 1.5f);
        ImGui::SameLine();
        ImGui::BeginChild("frames", ImVec2(0.0f, thumb * 1.5f + ImGui::GetStyle().ScrollbarSize), ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar);
        std::optional<std::pair<int, int>> move;
        for (int i = 0; i < frames; ++i) {
            ImGui::PushID(i);
            if (i > 0) {
                ImGui::SameLine();
            }
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("frame", ImVec2(thumb, thumb))) {
                state.frame = i;
            }
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload("ANITILE_FRAME", &i, sizeof(int));
                ImGui::Text("%d", i + 1);
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ANITILE_FRAME")) {
                    move = std::make_pair(*static_cast<const int*>(payload->Data), i);
                }
                ImGui::EndDragDropTarget();
            }
            ImDrawList& frameList = *ImGui::GetWindowDrawList();
            frameList.AddRectFilled(a, ImVec2(a.x + thumb, a.y + thumb), IM_COL32(20, 20, 24, 255));
            masters.draw(frameList, selected->frames[static_cast<std::size_t>(i)], a, ImVec2(a.x + thumb, a.y + thumb));
            frameList.AddText(ImVec2(a.x + 2.0f, a.y + 1.0f), IM_COL32(255, 255, 255, 230),
                              std::to_string(i + 1).c_str());
            if (i == state.frame) {
                frameList.AddRect(a, ImVec2(a.x + thumb, a.y + thumb), IM_COL32(255, 230, 90, 255), 0.0f, 2.5f);
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (move && move->first != move->second) {
            data::TilemapDef after = tilemap;
            std::vector<data::ImageCell>& list2 = after.anitile(id)->frames;
            const data::ImageCell frame = list2[static_cast<std::size_t>(move->first)];
            list2.erase(list2.begin() + move->first);
            list2.insert(list2.begin() + move->second, frame);
            state.frame = move->second;
            commitTilemap(after, trf("history.anitileFrames", tilemap.id));
        }
        ImGui::BeginDisabled(state.frame < 0 || frames <= 1);
        if (ImGui::Button(tr("tilemapper.deleteFrame"))) {
            data::TilemapDef after = tilemap;
            std::vector<data::ImageCell>& list2 = after.anitile(id)->frames;
            list2.erase(list2.begin() + state.frame);
            state.frame = std::min(state.frame, static_cast<int>(list2.size()) - 1);
            commitTilemap(after, trf("history.anitileFrames", tilemap.id));
        }
        ImGui::EndDisabled();
    } else {
        textWrapped(trf("tilemapper.anitileEmpty", std::to_string(column), std::to_string(row)).c_str());
    }
    ImGui::Separator();
    const int imageIndex = std::clamp(state.image, 0, std::max(0, static_cast<int>(tilemap.images.size()) - 1));
    const std::optional<MasterPick> pick = drawMasterImage(tilemap, masters, false, [&](int c, int r) -> ImU32 {
        if (selected == nullptr) {
            return 0;
        }
        for (const data::ImageCell& frame : selected->frames) {
            if (frame.image == imageIndex && frame.column == c && frame.row == r) {
                return IM_COL32(255, 230, 90, 70);
            }
        }
        return 0;
    });
    if (pick) {
        // Щелчок — новый кадр в конец ленты (нет анитайла — новый в выбранной ячейке палитры); с Shift — замена
        // выбранного кадра.
        data::TilemapDef after = tilemap;
        data::AnitileDef* target = itemAt(after.anitiles, column, row);
        if (target == nullptr) {
            const int id = freeId(tilemap.anitiles, data::kMaxTilemapItemId);
            if (id == 0 || static_cast<int>(tilemap.anitiles.size()) >= data::kMaxTilemapAnitiles) {
                showError(tr("tilemapper.paletteFull"));
                ImGui::EndChild();
                return;
            }
            data::AnitileDef anitile;
            anitile.id = id;
            anitile.x = column;
            anitile.y = row;
            anitile.name = trf("tilemapper.anitileName", std::to_string(id));
            after.anitiles.push_back(std::move(anitile));
            target = &after.anitiles.back();
        }
        if (pick->shift && state.frame >= 0 && static_cast<std::size_t>(state.frame) < target->frames.size()) {
            target->frames[static_cast<std::size_t>(state.frame)] = pick->first;
        } else if (static_cast<int>(target->frames.size()) < data::kMaxAnitileFrames) {
            target->frames.push_back(pick->first);
            state.frame = static_cast<int>(target->frames.size()) - 1;
        }
        commitTilemap(after, trf("history.anitileFrames", tilemap.id));
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------
// Раздел «Тенетайлы» (доработка M13d): одна палитра ячеек из мастер-файлов, а в ней — тенетайлы: прямоугольники
// до 8×8 ячеек (1×1 — тайл, больше — мультитайл). Тенетайл отбрасывает тень, как персонаж, на каком бы слое
// карты он ни лежал. Рамка мышью по палитре выбирает ячейки, «Сделать тенетайлом» превращает их в тенетайл
// (тенетайлы под рамкой заменяются), «Разбить» его удаляет — ячейки остаются. Свойства — у каждой ячейки.

namespace {

bool overlaps(const data::ShadowtileDef& item, int column, int row, int width, int height) {
    return item.x < column + width && column < item.x + item.width && item.y < row + height &&
           row < item.y + item.height;
}

} // namespace

void EditorApp::drawShadowtileSection(const data::TilemapDef& tilemap, const MasterSet& masters) {
    TilemapperState& state = m_tilemapper;
    const std::string label = trf("history.editTilemap", tilemap.id);
    const data::TilesetDef& palette = tilemap.shadowtilePalette;
    hintWrapped(tr("tilemapper.shadowtilesHint"));
    // Размер палитры: тенетайлы, что за её краем, удаляются (карты об этом спросят).
    const auto resize = [&](int columns, int rows) {
        data::TilemapDef after = tilemap;
        after.shadowtilePalette.resize(columns, rows);
        std::erase_if(after.shadowtiles, [&](const data::ShadowtileDef& item) {
            return item.x + item.width > columns || item.y + item.height > rows;
        });
        commitTilemap(after, trf("history.resizePalette", tilemap.id));
    };
    ImGui::PushItemWidth(ImGui::GetFontSize() * 6.0f);
    int value = 0;
    if (intField(tr("tilemapper.columns"), palette.columns, value)) {
        resize(std::clamp(value, 1, data::kMaxPaletteSide), palette.rows);
    }
    ImGui::SameLine();
    if (intField(tr("tilemapper.rows"), palette.rows, value)) {
        resize(palette.columns, std::clamp(value, 1, data::kMaxPaletteSide));
    }
    ImGui::PopItemWidth();

    state.column = std::clamp(state.column, 0, palette.columns - 1);
    state.row = std::clamp(state.row, 0, palette.rows - 1);
    state.selectWidth = std::clamp(state.selectWidth, 1, palette.columns - state.column);
    state.selectHeight = std::clamp(state.selectHeight, 1, palette.rows - state.row);
    const int selColumn = state.column;
    const int selRow = state.row;
    const int selWidth = state.selectWidth;
    const int selHeight = state.selectHeight;
    bool filled = false;
    for (int row = selRow; row < selRow + selHeight && !filled; ++row) {
        for (int column = selColumn; column < selColumn + selWidth && !filled; ++column) {
            filled = palette.cell(column, row) != nullptr;
        }
    }
    const bool fits = selWidth <= data::kMaxMultitileSide && selHeight <= data::kMaxMultitileSide;
    const auto covered = std::ranges::count_if(tilemap.shadowtiles, [&](const data::ShadowtileDef& item) {
        return overlaps(item, selColumn, selRow, selWidth, selHeight);
    });
    const bool room = static_cast<int>(tilemap.shadowtiles.size()) - covered < data::kMaxTilemapShadowtiles;
    ImGui::SameLine();
    ImGui::BeginDisabled(!fits || !filled || !room);
    if (ImGui::Button(trf("tilemapper.makeShadowtile", std::to_string(selWidth), std::to_string(selHeight)).c_str())) {
        data::TilemapDef after = tilemap;
        data::ShadowtileDef item;
        // Тенетайл с тем же левым верхним углом сохраняет ID и имя: части на картах остаются на месте. Иначе ID —
        // свободный и до замены (части заменённых тенетайлов не перейдут к новому).
        if (const data::ShadowtileDef* same = tilemap.shadowtileAt(selColumn, selRow);
            same != nullptr && same->x == selColumn && same->y == selRow) {
            item.id = same->id;
            item.name = same->name;
        } else {
            item.id = freeId(tilemap.shadowtiles, data::kMaxTilemapItemId);
        }
        std::erase_if(after.shadowtiles, [&](const data::ShadowtileDef& other) {
            return overlaps(other, selColumn, selRow, selWidth, selHeight);
        });
        if (item.id == 0) {
            item.id = freeId(after.shadowtiles, data::kMaxTilemapItemId);
        }
        if (item.name.empty()) {
            item.name = trf("tilemapper.shadowtileName", std::to_string(item.id));
        }
        item.x = selColumn;
        item.y = selRow;
        item.width = selWidth;
        item.height = selHeight;
        after.shadowtiles.push_back(std::move(item));
        std::ranges::sort(after.shadowtiles, {}, &data::ShadowtileDef::id);
        commitTilemap(after, trf("history.makeShadowtile", tilemap.id));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr(!fits ? "tilemapper.shadowtileTooBig" : "tilemapper.makeShadowtileHint"));
    }
    const data::ShadowtileDef* current = tilemap.shadowtileAt(selColumn, selRow);
    ImGui::SameLine();
    ImGui::BeginDisabled(current == nullptr);
    if (ImGui::Button(tr("tilemapper.splitShadowtile")) && current != nullptr) {
        data::TilemapDef after = tilemap;
        const int id = current->id;
        std::erase_if(after.shadowtiles, [&](const data::ShadowtileDef& item) { return item.id == id; });
        commitTilemap(after, trf("history.splitShadowtile", tilemap.id));
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tr("tilemapper.splitShadowtileHint"));
    }

    const float cell = static_cast<float>(data::kTileSize);
    const float half = paletteWidth();
    const float sectionSize = sectionHeight();
    ImGui::BeginChild("palette", ImVec2(half, sectionSize), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const GridState grid = drawGrid("grid", palette.columns, palette.rows, cell,
                                    [&](ImDrawList& list, int column, int row, ImVec2 a, ImVec2 b) {
                                        const data::PaletteCell* paletteCell = palette.cell(column, row);
                                        if (paletteCell == nullptr) {
                                            return;
                                        }
                                        masters.draw(list, paletteCell->src, a, b);
                                        if (state.properties) {
                                            drawPropsBadge(list, paletteCell->props, a, b);
                                        }
                                    });
    // Тенетайлы — голубыми рамками (без тени — серыми), текущий — ярче.
    for (const data::ShadowtileDef& item : tilemap.shadowtiles) {
        const bool active = current != nullptr && current->id == item.id;
        const ImU32 color = item.shadow ? (active ? IM_COL32(120, 220, 255, 255) : IM_COL32(90, 170, 230, 170))
                                        : (active ? IM_COL32(220, 220, 220, 255) : IM_COL32(160, 160, 160, 170));
        outline(grid, item.x, item.y, item.width, item.height, color, active ? 2.5f : 1.5f);
    }
    const bool selecting = !state.properties || state.brush == TileBrush::Select;
    if (state.paletteDrag && selecting) {
        const int column = grid.hovered ? grid.column : state.column;
        const int row = grid.hovered ? grid.row : state.row;
        const int fromColumn = std::min(state.paletteDrag->first, column);
        const int fromRow = std::min(state.paletteDrag->second, row);
        state.column = fromColumn;
        state.row = fromRow;
        state.selectWidth = std::abs(column - state.paletteDrag->first) + 1;
        state.selectHeight = std::abs(row - state.paletteDrag->second) + 1;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            state.paletteDrag.reset();
        }
    } else {
        state.paletteDrag.reset();
    }
    outline(grid, state.column, state.row, state.selectWidth, state.selectHeight, IM_COL32(255, 230, 90, 255), 2.5f);
    if (state.properties) {
        paintProps(
            tilemap, grid,
            [&](data::TilemapDef& after, int column, int row) -> data::TileProps* {
                data::PaletteCell* paletteCell = after.shadowtilePalette.at(column, row);
                return paletteCell != nullptr && paletteCell->filled ? &paletteCell->props : nullptr;
            },
            static_cast<int>(state.brush), state.brushPassage, state.brushTerrain, state.stroke, state.strokeCells,
            [&](const data::TilemapDef& after) { commitTilemap(after, label); },
            [&] { return Transaction(*m_project, trf("history.tileProps", tilemap.id), {}); });
    }
    if (grid.hovered) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && selecting) {
            state.column = grid.column;
            state.row = grid.row;
            state.selectWidth = 1;
            state.selectHeight = 1;
            state.paletteDrag = std::pair{grid.column, grid.row};
        }
        if (const data::PaletteCell* paletteCell = palette.cell(grid.column, grid.row)) {
            std::string tooltip =
                trf("tilemapper.cellTooltip", std::to_string(grid.column), std::to_string(grid.row),
                    std::to_string(paletteCell->src.image + 1), std::to_string(paletteCell->src.column),
                    std::to_string(paletteCell->src.row), tr(passageKey(paletteCell->props.passage)),
                    std::to_string(paletteCell->props.terrainTag));
            if (const data::ShadowtileDef* item = tilemap.shadowtileAt(grid.column, grid.row)) {
                tooltip += "\n" + trf("tilemapper.shadowtileTooltip", m_project->text(item->name),
                                      std::to_string(item->width), std::to_string(item->height));
            }
            ImGui::SetTooltip("%s", tooltip.c_str());
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && palette.cell(grid.column, grid.row) != nullptr) {
            data::TilemapDef after = tilemap;
            *after.shadowtilePalette.at(grid.column, grid.row) = {};
            commitTilemap(after, trf("history.clearCell", tilemap.id));
        }
    }
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Delete, false) &&
        palette.cell(state.column, state.row) != nullptr) {
        data::TilemapDef after = tilemap;
        *after.shadowtilePalette.at(state.column, state.row) = {};
        commitTilemap(after, trf("history.clearCell", tilemap.id));
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("master", ImVec2(masterWidth(), sectionSize), ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    // Тенетайл под выбранной ячейкой — имя и размер; ниже — поля ячейки.
    if (current != nullptr) {
        std::string name;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
        if (textField(tr("tilemapper.shadowtileField"), m_project->text(current->name), name)) {
            data::TilemapDef after = tilemap;
            Transaction edit(*m_project, label, {m_project->stringsPath()});
            const int id = current->id;
            for (data::ShadowtileDef& item : after.shadowtiles) {
                if (item.id == id) {
                    item.name = m_project->setText(current->name, name);
                }
            }
            applyTilemap(*m_project, edit, after);
            edit.commit(m_history);
        }
        ImGui::SameLine();
        ImGui::TextDisabled("%s", trf("tilemapper.shadowtileSize", std::to_string(current->id),
                                      std::to_string(current->width), std::to_string(current->height))
                                      .c_str());
        // Тень (последние штрихи M13d): без неё тенетайл рисуется с персонажами, но тени не даёт.
        bool shadow = current->shadow;
        if (ImGui::Checkbox(tr("tilemapper.castsShadow"), &shadow)) {
            data::TilemapDef after = tilemap;
            after.shadowtile(current->id)->shadow = shadow;
            commitTilemap(after, trf("history.tileShadow", tilemap.id));
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("tilemapper.shadowtileShadowHint"));
        }
    } else {
        hintWrapped(tr("tilemapper.noShadowtileHere"));
    }
    if (const data::PaletteCell* selected = palette.cell(state.column, state.row)) {
        ImGui::TextUnformatted(trf("tilemapper.cellFields", std::to_string(state.column), std::to_string(state.row),
                                   std::to_string(selected->src.image + 1), std::to_string(selected->src.column),
                                   std::to_string(selected->src.row))
                                   .c_str());
        data::TileProps props = selected->props;
        if (drawTileProps(props)) {
            data::TilemapDef after = tilemap;
            after.shadowtilePalette.at(state.column, state.row)->props = props;
            commitTilemap(after, trf("history.tileProps", tilemap.id));
        }
    } else {
        hintWrapped(trf("tilemapper.cellEmpty", std::to_string(state.column), std::to_string(state.row)).c_str());
    }
    ImGui::Separator();
    if (const std::optional<MasterPick> pick = drawMasterImage(tilemap, masters, true, {})) {
        // Ячейка или рамка мастер-файла — в палитру с выбранной ячейки (как у тайлсета); рамка выбирает
        // поставленные ячейки — их сразу можно сделать тенетайлом.
        data::TilemapDef after = tilemap;
        const int fromColumn = std::min(pick->first.column, pick->last.column);
        const int fromRow = std::min(pick->first.row, pick->last.row);
        const int width = std::abs(pick->last.column - pick->first.column) + 1;
        const int height = std::abs(pick->last.row - pick->first.row) + 1;
        for (int dy = 0; dy < height; ++dy) {
            for (int dx = 0; dx < width; ++dx) {
                if (data::PaletteCell* paletteCell = after.shadowtilePalette.at(state.column + dx, state.row + dy)) {
                    *paletteCell = {true, {pick->first.image, fromColumn + dx, fromRow + dy}, {}};
                }
            }
        }
        commitTilemap(after, trf("history.placeTile", tilemap.id));
        if (width == 1 && height == 1) {
            state.selectWidth = 1;
            state.selectHeight = 1;
            if (++state.column >= palette.columns) {
                state.column = 0;
                state.row = std::min(state.row + 1, palette.rows - 1);
            }
        } else {
            state.selectWidth = width;
            state.selectHeight = height;
        }
    }
    ImGui::EndChild();
}

} // namespace rccfrg::editor
