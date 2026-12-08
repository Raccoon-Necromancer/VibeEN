// Рендерер без GPU для тестов (M7b: один на все наборы — раньше у тестов текста, экранов и сцены карты была своя
// копия). Текстуры — только номера; считает обновления и удаления текстур, по желанию запоминает спрайты.

#pragma once

#include <rccfrg/render/filters.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/viewport.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::test {

class FakeRenderer final : public render::Renderer {
public:
    struct Sprite {
        render::RectF source;
        render::RectF target;
        render::Color tint;
        render::BlendMode blend = render::BlendMode::Normal;
        std::uint32_t texture = 0;
    };
    // Вызов drawGeometry (частицы, M13a).
    struct GeometryDraw {
        std::uint32_t texture = 0;
        std::uint32_t firstIndex = 0;
        std::uint32_t indexCount = 0;
        render::BlendMode blend = render::BlendMode::Normal;
    };

    // Окно width × height физических пикселей (область вывода — computeViewport); recordSprites — запоминать
    // спрайты в sprites (тестам текста).
    explicit FakeRenderer(int width = 1280, int height = 720, bool recordSprites = false)
        : vp(render::computeViewport(width, height)), m_recordSprites(recordSprites) {}

    std::vector<Sprite> sprites;
    int textureUpdates = 0;
    int destroyedTextures = 0;
    int replacedTextures = 0;
    int targetPasses = 0; // проходов в цели (beginPass)
    int filterDraws = 0; // drawFilter и blurTexture
    int snapshots = 0; // snapshotWorld, ответивших «будет в этом кадре»
    std::vector<render::ScreenFilter> worldFilters; // последние setWorldFilters
    std::vector<render::Vertex2D> geometry; // вершины последнего uploadGeometry
    std::vector<GeometryDraw> geometryDraws; // запоминаются, если recordSprites
    render::Viewport vp;

    render::Texture createTexture(const render::Image& image, render::TextureFilter /*filter*/) override {
        return {++m_nextId, image.width, image.height};
    }
    bool updateTexture(const render::Texture& /*texture*/, int /*x*/, int /*y*/,
                       const render::Image& /*region*/) override {
        ++textureUpdates;
        return true;
    }
    bool replaceTexture(render::Texture& texture, const render::Image& image,
                        render::TextureFilter /*filter*/) override {
        ++replacedTextures;
        texture.width = image.width;
        texture.height = image.height;
        return texture.valid();
    }
    render::Texture whiteTexture() const override { return {1000, 1, 1}; }
    void destroyTexture(render::Texture& texture) override {
        if (texture.valid()) {
            ++destroyedTextures;
        }
        texture = {};
    }
    render::SpriteMesh createSpriteMesh(const render::Texture& /*texture*/,
                                        std::span<const render::SpriteQuad> /*quads*/) override {
        return {};
    }
    void destroySpriteMesh(render::SpriteMesh& mesh) override { mesh = {}; }
    void setWorldScaling(render::WorldScaling /*scaling*/) override {}
    render::WorldScaling worldScaling() const override { return render::WorldScaling::PixelArt; }
    double worldSnapScale() const override { return 1.0; }
    bool beginFrame(render::Color /*barColor*/) override { return true; }
    const render::Viewport& viewport() const override { return vp; }
    void setView(const render::RectF& /*logicalRect*/) override {}
    void drawSprite(const render::Texture& texture, const render::RectF& source, const render::RectF& target,
                    render::Color tint, render::BlendMode blend) override {
        if (m_recordSprites) {
            sprites.push_back({source, target, tint, blend, texture.id});
        }
    }
    using render::Renderer::drawSpriteMesh;
    void drawSpriteMesh(const render::SpriteMesh& /*mesh*/, const render::MeshDrawParams& /*params*/) override {}
    render::GeometryRange uploadGeometry(std::span<const render::Vertex2D> vertices,
                                         std::span<const std::uint32_t> indices) override {
        if (m_recordSprites) {
            geometry.assign(vertices.begin(), vertices.end());
        }
        return {1, 0, 0, static_cast<std::uint32_t>(indices.size())};
    }
    void drawGeometry(const render::Texture& texture, const render::GeometryRange& /*geometry*/,
                      std::uint32_t firstIndex, std::uint32_t indexCount, render::BlendMode blend) override {
        if (m_recordSprites) {
            geometryDraws.push_back({texture.id, firstIndex, indexCount, blend});
        }
    }
    render::RenderTarget createRenderTarget(int width, int height, render::TargetFormat format) override {
        const std::uint32_t id = ++m_nextId;
        return {id, {id, width, height}, format};
    }
    void destroyRenderTarget(render::RenderTarget& target) override {
        if (target.valid()) {
            ++destroyedTextures;
        }
        target = {};
    }
    bool beginPass(const render::RenderTarget& target, std::optional<render::Color> /*clear*/) override {
        ++targetPasses;
        return target.valid();
    }
    void endPass() override {}
    void drawFilter(const render::Texture& /*source*/, const render::RectF& /*sourceRect*/,
                    const render::ScreenFilter& /*filter*/) override {
        ++filterDraws;
    }
    void blurTexture(const render::Texture& /*source*/, const render::RenderTarget& /*dest*/, float /*radius*/,
                     int /*downscale*/) override {
        ++filterDraws;
    }
    void setWorldFilters(std::span<const render::ScreenFilter> filters) override {
        worldFilters.assign(filters.begin(), filters.end());
    }
    bool snapshotWorld(const render::RenderTarget& target) override {
        if (target.valid()) {
            ++snapshots;
        }
        return target.valid();
    }
    void readTarget(const render::RenderTarget& target, std::function<void(render::Image)> done) override {
        render::Image image;
        image.width = target.width();
        image.height = target.height();
        image.pixels.assign(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4u, 128);
        if (done) {
            done(std::move(image));
        }
    }
    void setClip(const render::PixelRect& /*rect*/) override {}
    void resetClip() override {}
    void beginUi() override {}
    void endFrame() override {}
    void onWindowResized() override {}
    void onSurfaceLost() override {}
    void onSurfaceRestored() override {}
    void requestScreenshot(const std::string& /*path*/) override {}
    std::string deviceName() const override { return "fake"; }
    render::FrameStats frameStats() const override { return {}; }

private:
    std::uint32_t m_nextId = 0;
    bool m_recordSprites = false;
};

} // namespace rccfrg::test
