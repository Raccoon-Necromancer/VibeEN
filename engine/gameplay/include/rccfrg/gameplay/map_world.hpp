#pragma once

#include <rccfrg/anim/clip_player.hpp>
#include <rccfrg/core/frame_arena.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/character_sheet.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/tile_table.hpp>
#include <rccfrg/gameplay/shadowtiles.hpp>
#include <rccfrg/physics/collision.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/scene/components.hpp>

#include <cstdint>
#include <optional>
#include <vector>

namespace rccfrg::gameplay {

using data::Direction;

// Сколько логических шагов занимает переход на соседнюю клетку (не зависит от размера тайла).
inline constexpr int kWalkStepTicks = 12; // 5 клеток в секунду
inline constexpr int kDashStepTicks = 6; // бег вдвое быстрее

// Лист персонажа вместе с текстурой (текстуры нет в тестах без рендера). Текстура — хэндл реестра ресурсов
// (M12c): лист держит её, а перезагрузка картинки подменяет её на месте.
struct CharacterSheet {
    data::CharacterSheetDef def;
    core::Handle<render::Texture> image;

    [[nodiscard]] render::Texture texture() const noexcept {
        const render::Texture* loaded = image.get();
        return loaded != nullptr ? *loaded : render::Texture{};
    }
};

// --- компоненты, которые нужны геймплею ----------------------------------------

// Шаг с клетки на клетку.
struct StepMovement {
    bool moving = false;
    float fromX = 0.0f;
    float fromY = 0.0f;
    float toX = 0.0f;
    float toY = 0.0f;
    int elapsed = 0;
    int length = kWalkStepTicks;
    bool dash = false;
};

struct Body {
    physics::BodyId id = physics::kNoBody;
    bool through = false; // как у тела в мире столкновений (MapWorld::setThrough меняет оба)
};

// Вид персонажа: лист персонажа или тайл (графика страницы { "tile": { ... } }).
struct CharacterGraphic {
    const CharacterSheet* sheet = nullptr;
    int tile = -1; // тайл таблицы тайлов карты вместо листа; -1 — нет
    anim::ClipPlayer clip;
    data::EventPriority priority = data::EventPriority::Same;
    // Отбрасывает тень (M13d): у героя — всегда, у события — флажок «тень» страницы (по умолчанию у персонажей да, у
    // тайловых нет).
    bool shadow = true;

    [[nodiscard]] bool visible() const noexcept { return sheet != nullptr || tile >= 0; }
};

// Герой, которым управляет игрок.
struct PlayerTag {};

struct CharacterSpawn {
    int x = 0;
    int y = 0;
    Direction direction = Direction::Down;
    const CharacterSheet* sheet = nullptr;
    data::EventPriority priority = data::EventPriority::Same;
    bool through = false;
    std::uint32_t stableId = 0;
};

// Куда игрок хочет шагнуть.
struct StepIntent {
    Direction primary = Direction::Down;
    std::optional<Direction> secondary; // для диагонального ввода — вторая ось

    friend bool operator==(const StepIntent&, const StepIntent&) = default;
};

// Сдвиг, который переводит координату position на зацикленную ось длиной size: в [0, size). Внутри — 0.
[[nodiscard]] float wrapShift(float position, float size) noexcept;

// Порядок отрисовки персонажей: сначала «ниже персонажей», затем на их уровне по Y (кто ниже
// на экране — тот ближе), затем «выше персонажей». При равенстве — по стабильному ID, чтобы
// порядок не «мигал».
struct DrawKey {
    data::EventPriority priority = data::EventPriority::Same;
    float groundY = 0.0f;
    std::uint32_t stableId = 0;

    friend bool operator<(const DrawKey& a, const DrawKey& b) noexcept;
};

// Мир карты: сущности (герой, события), столкновения и общий таймер анимации тайлов.
// Работает без окна и рендера, поэтому его логика покрыта модульными тестами.
class MapWorld {
public:
    // Таблица тайлов карты строится по tilemaps (тайлмапы проекта): Used — только нарисованное (игра).
    MapWorld(data::MapDef map, const data::TilemapDatabase& tilemaps,
             data::MapTileTable::Scope scope = data::MapTileTable::Scope::Used);

    MapWorld(const MapWorld&) = delete;
    MapWorld& operator=(const MapWorld&) = delete;

    [[nodiscard]] const data::MapDef& map() const noexcept { return m_map; }
    [[nodiscard]] const data::MapTileTable& tileTable() const noexcept { return m_table; }
    // Части тенетайлов и анитайлы с тенью (доработка M13d): рисуются с персонажами и (с флажком) отбрасывают тень.
    [[nodiscard]] const ShadowtileIndex& shadowtiles() const noexcept { return m_shadowtiles; }
    [[nodiscard]] std::size_t shadowtileCount() const noexcept {
        return m_shadowtiles.size() - m_shadowtiles.anitileCount() - m_shadowtiles.autotileCount();
    }
    [[nodiscard]] static constexpr int tileSize() noexcept { return data::kTileSize; }
    [[nodiscard]] float pixelWidth() const noexcept { return static_cast<float>(m_map.width * tileSize()); }
    [[nodiscard]] float pixelHeight() const noexcept { return static_cast<float>(m_map.height * tileSize()); }

    [[nodiscard]] scene::World& registry() noexcept { return m_registry; }
    [[nodiscard]] const scene::World& registry() const noexcept { return m_registry; }
    [[nodiscard]] physics::CollisionWorld& collision() noexcept { return m_collision; }
    [[nodiscard]] const physics::CollisionWorld& collision() const noexcept { return m_collision; }

    scene::Entity spawnCharacter(const CharacterSpawn& spawn);
    // Сменить графику, приоритет и «сквозь» персонажа (смена страницы события). Без листа и тайла
    // (tile < 0) персонаж невидим. Тело пересоздаётся в той же клетке: «на уровне персонажей» — твёрдое.
    void reconfigureCharacter(scene::Entity entity, const CharacterSheet* sheet, data::EventPriority priority,
                              bool through, int tile = -1);

    // Начало логического шага: запомнить положения для интерполяции.
    void beginStep();
    // Продвинуть начатые шаги по клеткам.
    void advanceMovement();
    // Попробовать шагнуть: если объект стоит, он поворачивается в сторону direction и,
    // если путь свободен, начинает шаг. Возвращает true, если шаг начат.
    bool tryStep(scene::Entity entity, Direction direction, bool dash);
    // Шаг заданной длительности (в логических шагах на клетку) — для жителей с разной скоростью.
    bool tryStep(scene::Entity entity, Direction direction, int stepTicks);
    // То же для намерения с запасным направлением: если основное закрыто, а запасное свободно,
    // шаг идёт по запасному; если закрыты оба — только поворот в основную сторону.
    bool tryStep(scene::Entity entity, const StepIntent& intent, bool dash);
    // Обновить анимации персонажей (ходьба во время шага, иначе ожидание) и таймер тайлов.
    void updateAnimations();
    // Персонажи, у которых в последнем updateAnimations() был кадр с событием "footstep" (M15b: звук шага).
    [[nodiscard]] const std::vector<scene::Entity>& footsteps() const noexcept { return m_footsteps; }

    [[nodiscard]] bool isMoving(scene::Entity entity) const;
    // Поставить персонажа в клетку сразу, без шага (перенос в пределах карты).
    void teleport(scene::Entity entity, int x, int y, std::optional<Direction> direction);
    // «Сквозь»: проходит через стены и других (шаг маршрута "through").
    void setThrough(scene::Entity entity, bool through);
    [[nodiscard]] bool isThrough(scene::Entity entity) const;
    [[nodiscard]] physics::BodyId bodyOf(scene::Entity entity) const;
    [[nodiscard]] std::uint64_t time() const noexcept { return m_time; }

    // Персонаж или часть тенетайла в списке отрисовки и сдвиг копии карты, в которой его рисовать (зацикленная карта,
    // M13c).
    struct CharacterDraw {
        scene::Entity entity = scene::kNoEntity; // kNoEntity — часть тенетайла
        float offsetX = 0.0f;
        float offsetY = 0.0f;
        int piece = -1; // часть тенетайла: номер в shadowtiles() (доработка M13d)
    };
    // Персонажи с графикой и части тенетайлов в порядке отрисовки — по линии ног (у части — нижний край мультитайла);
    // при равной линии часть тенетайла — раньше персонажа. area — только те, чья клетка (с интерполяцией) задевает
    // эту область мира (пиксели): на карте с тысячами жителей не сортируются и не рисуются те, кого не видно (M7b).
    // copies — копии зацикленной карты в области (render::worldCopies): персонаж у края попадает в список в каждой
    // копии, где его видно, порядок — общий для всех копий. Список — в кадровой арене (M12d): он верен до конца кадра.
    [[nodiscard]] core::FrameVector<CharacterDraw> charactersInDrawOrder(double alpha,
                                                                         const render::RectF* area = nullptr,
                                                                         const render::WorldCopies& copies = {}) const;

private:
    data::MapDef m_map;
    data::MapTileTable m_table;
    ShadowtileIndex m_shadowtiles;
    scene::World m_registry;
    physics::CollisionWorld m_collision;
    std::uint64_t m_time = 0;
    std::vector<scene::Entity> m_footsteps;
};

// Намерение шага из вектора ввода (стик, клавиши, направление на палец).
// Меньше deadZone — нет намерения. Почти диагональ — сначала ось, перпендикулярная взгляду:
// так, удерживая «вправо-вниз», персонаж идёт лесенкой, а вдоль стены просто идёт по второй оси.
[[nodiscard]] std::optional<StepIntent> intentFromVector(float x, float y, Direction facing,
                                                         float deadZone = 0.3f) noexcept;

} // namespace rccfrg::gameplay
