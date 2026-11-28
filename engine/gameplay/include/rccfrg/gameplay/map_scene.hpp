#pragma once

#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/map_world.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/camera.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/tilemap.hpp>
#include <rccfrg/scene/scene_manager.hpp>

#include <memory>
#include <string>
#include <vector>

namespace rccfrg::gameplay {

// Экран карты: герой ходит по клеткам, камера следует за ним.
//
// Управление:
//  * стрелки/WASD, стик или крестовина — шаг в сторону; Shift или X/□ — бег;
//  * мышь или палец (пока нажаты) — шаг в сторону указателя относительно героя;
//  * Esc/X, кнопка B, «Назад» на Android — рамка безопасной области 1280×720 (для проверки).
class MapScene final : public scene::Scene {
public:
    struct Start {
        std::string mapId;
        int x = 0;
        int y = 0;
        Direction direction = Direction::Down;
    };

    // Ошибка загрузки — в тексте результата.
    [[nodiscard]] static data::LoadResult<std::unique_ptr<MapScene>> create(const GameData& game,
                                                                            ResourceCache& resources,
                                                                            input::Input& input, const Start& start);

    void update() override;
    void draw(render::Renderer& renderer, double alpha) override;

    [[nodiscard]] const MapWorld& world() const noexcept { return *m_world; }
    [[nodiscard]] scene::Entity player() const noexcept { return m_player; }
    // Для заголовка окна: название карты и клетка героя.
    [[nodiscard]] std::string statusText() const;

private:
    MapScene(input::Input& input, std::unique_ptr<MapWorld> world, render::Texture tileset, std::string mapName);

    [[nodiscard]] std::optional<StepIntent> playerIntent() const;
    [[nodiscard]] bool screenToWorld(float pixelX, float pixelY, float& worldX, float& worldY) const;
    void buildTileLayers(render::Renderer& renderer);
    void drawTiles(render::Renderer& renderer, bool above, const render::RectF& view);
    void drawCharacters(render::Renderer& renderer, double alpha, double scale);
    void drawSafeArea(render::Renderer& renderer) const;

    input::Input& m_input;
    std::unique_ptr<MapWorld> m_world;
    render::Texture m_tilesetTexture;

    // Графика слоя карты: статичные тайлы — чанками в памяти GPU, анимированные (вода) —
    // списком клеток, они рисуются каждый кадр поверх чанков своего слоя.
    struct AnimatedCell {
        int x = 0;
        int y = 0;
        int tile = 0;
    };
    struct TileLayerGraphics {
        render::ChunkedTileLayer chunks[2]; // [0] — под персонажами, [1] — над ними
        std::vector<AnimatedCell> animated[2];
    };
    std::vector<TileLayerGraphics> m_tileLayers;
    scene::Entity m_player = scene::kNoEntity;
    std::string m_mapName;
    bool m_showSafeArea = false;

    // Вид с последней отрисовки: нужен, чтобы перевести координаты указателя в мир.
    bool m_haveView = false;
    render::Viewport m_lastViewport;
    render::Camera2D m_lastCamera;
};

} // namespace rccfrg::gameplay
