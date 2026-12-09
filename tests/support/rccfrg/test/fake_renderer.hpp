// Рендерер без GPU для тестов (M7b: один на все наборы — раньше у тестов текста, экранов и сцены карты была своя
// копия). Текстуры — только номера; считает обновления и удаления текстур, по желанию запоминает спрайты.

#pragma once

#include <rccfrg/render/filters.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/shader.hpp>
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
        std::uint32_t shader = 0; // drawMaterial (M13e): шейдер материала
        float sdfEdge = -1.0f; // drawSdf (M13e): порог края; < 0 — обычный спрайт
        render::ShaderParams shaderParams; // drawMaterial
        float sdfSoftness = 0.0f; // drawSdf: мягкость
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
    int textureWrites = 0; // writeTexture
    std::vector<render::PixelRect> writtenAreas; // их области
    int destroyedTextures = 0;
    int replacedTextures = 0;
    int targetPasses = 0; // проходов в цели (beginPass)
    std::vector<std::optional<render::Color>> passClears; // их цвета заливки (M13d)
    std::vector<std::uint32_t> passTargets; // и цели
    int gpuSections = 0; // beginGpuSection (M13d)
    int filterDraws = 0; // drawFilter и blurTexture
    int snapshots = 0; // snapshotWorld, ответивших «будет в этом кадре»
    std::vector<render::ScreenFilter> worldFilters; // последние setWorldFilters
    std::vector<render::ScreenFilter> screenFilters; // последние setScreenFilters (M13e)
    render::ShaderFrame shaderFrame; // последний setShaderFrame (M13e)
    int shadersCreated = 0; // createShader (M13e)
    int shadersDestroyed = 0;
    std::vector<render::Vertex2D> geometry; // вершины последнего uploadGeometry
    std::vector<GeometryDraw> geometryDraws; // запоминаются, если recordSprites
    std::vector<render::MeshDrawParams> meshDraws; // вызовы drawSpriteMesh, если recordSprites (M13c)
    std::vector<render::RectF> views; // вызовы setView, если recordSprites (M13c)
    std::vector<render::PixelRect> clips; // вызовы setClip, если recordSprites (доработка M13d)
    render::Viewport vp;

    render::Texture createTexture(const render::Image& image, render::TextureFilter /*filter*/) override {
        return {++m_nextId, image.width, image.height};
    }
    bool updateTexture(const render::Texture& /*texture*/, int /*x*/, int /*y*/,
                       const render::Image& /*region*/) override {
        ++textureUpdates;
        return true;
    }
    render::Texture createAlphaTexture(int width, int height, render::TextureFilter /*filter*/) override {
        return {++m_nextId, width, height};
    }
    bool writeTexture(const render::Texture& texture, const render::PixelRect& area,
                      std::span<const std::uint8_t> pixels, std::size_t rowPitch) override {
        if (!texture.valid() || area.x < 0 || area.y < 0 || area.width <= 0 || area.height <= 0 ||
            area.x + area.width > texture.width || area.y + area.height > texture.height ||
            rowPitch < static_cast<std::size_t>(area.width) ||
            pixels.size() <
                (static_cast<std::size_t>(area.height) - 1u) * rowPitch + static_cast<std::size_t>(area.width)) {
            return false;
        }
        ++textureWrites;
        writtenAreas.push_back(area);
        return true;
    }
    std::uint64_t frameNumber() const override { return m_frameNumber; }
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
                                        std::span<const render::SpriteQuad> quads) override {
        return {++m_nextMesh, static_cast<std::uint32_t>(quads.size())};
    }
    void destroySpriteMesh(render::SpriteMesh& mesh) override { mesh = {}; }
    void setWorldScaling(render::WorldScaling /*scaling*/) override {}
    render::WorldScaling worldScaling() const override { return render::WorldScaling::PixelArt; }
    using render::Renderer::worldSnapScale;
    double worldSnapScale(double zoom) const override { return zoom; }
    bool beginFrame(render::Color /*barColor*/) override {
        ++m_frameNumber;
        return true;
    }
    const render::Viewport& viewport() const override { return vp; }
    void setView(const render::RectF& logicalRect) override {
        if (m_recordSprites) {
            views.push_back(logicalRect);
        }
    }
    void drawSprite(const render::Texture& texture, const render::RectF& source, const render::RectF& target,
                    render::Color tint, render::BlendMode blend) override {
        if (m_recordSprites) {
            sprites.push_back({source, target, tint, blend, texture.id, 0, -1.0f, {}, 0.0f});
        }
    }
    using render::Renderer::drawSpriteMesh;
    void drawSpriteMesh(const render::SpriteMesh& /*mesh*/, const render::MeshDrawParams& params) override {
        if (m_recordSprites) {
            meshDraws.push_back(params);
        }
    }
    void drawSdf(const render::Texture& texture, const render::RectF& source, const render::RectF& target,
                 render::Color tint, float edge, float softness) override {
        if (m_recordSprites) {
            sprites.push_back({source, target, tint, render::BlendMode::Normal, texture.id, 0, edge, {}, softness});
        }
    }
    render::Shader createShader(std::span<const std::uint32_t> spirv, render::ShaderKind kind) override {
        if (spirv.empty()) {
            return {};
        }
        ++shadersCreated;
        return {++m_nextId, kind};
    }
    void destroyShader(render::Shader& shader) override {
        if (shader.valid()) {
            ++shadersDestroyed;
        }
        shader = {};
    }
    void setShaderFrame(const render::ShaderFrame& frame) override { shaderFrame = frame; }
    void drawMaterial(const render::Texture& texture, const render::RectF& source, const render::RectF& target,
                      render::Color tint, const render::Shader& shader, const render::ShaderParams& params) override {
        if (m_recordSprites) {
            sprites.push_back(
                {source, target, tint, render::BlendMode::Normal, texture.id, shader.id, -1.0f, params, 0.0f});
        }
    }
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
    bool beginPass(const render::RenderTarget& target, std::optional<render::Color> clear) override {
        ++targetPasses;
        passClears.push_back(clear);
        passTargets.push_back(target.id);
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
    void setScreenFilters(std::span<const render::ScreenFilter> filters) override {
        screenFilters.assign(filters.begin(), filters.end());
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
    void setClip(const render::PixelRect& rect) override {
        if (m_recordSprites) {
            clips.push_back(rect);
        }
    }
    void resetClip() override {}
    void beginUi() override {}
    void endFrame() override {}
    void onWindowResized() override {}
    void onSurfaceLost() override {}
    void onSurfaceRestored() override {}
    void requestScreenshot(const std::string& /*path*/) override {}
    void beginGpuSection() override { ++gpuSections; }
    std::string deviceName() const override { return "fake"; }
    render::FrameStats frameStats() const override { return {}; }

private:
    std::uint32_t m_nextId = 0;
    std::uint32_t m_nextMesh = 0;
    std::uint64_t m_frameNumber = 0;
    bool m_recordSprites = false;
};

} // namespace rccfrg::test
