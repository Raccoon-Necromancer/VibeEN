// Рендерер без GPU для тестов (M7b: один на все наборы — раньше у тестов текста, экранов и сцены карты была своя
// копия). Текстуры — только номера; считает обновления и удаления текстур, по желанию запоминает спрайты.

#pragma once

#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/viewport.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::test {

class FakeRenderer final : public render::Renderer {
public:
    struct Sprite {
        render::RectF source;
        render::RectF target;
    };

    // Окно width × height физических пикселей (область вывода — computeViewport); recordSprites — запоминать
    // спрайты в sprites (тестам текста).
    explicit FakeRenderer(int width = 1280, int height = 720, bool recordSprites = false)
        : vp(render::computeViewport(width, height)), m_recordSprites(recordSprites) {}

    std::vector<Sprite> sprites;
    int textureUpdates = 0;
    int destroyedTextures = 0;
    int replacedTextures = 0;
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
    void drawSprite(const render::Texture& /*texture*/, const render::RectF& source, const render::RectF& target,
                    render::Color /*tint*/) override {
        if (m_recordSprites) {
            sprites.push_back({source, target});
        }
    }
    void drawSpriteMesh(const render::SpriteMesh& /*mesh*/) override {}
    render::GeometryRange uploadGeometry(std::span<const render::Vertex2D> /*vertices*/,
                                         std::span<const std::uint32_t> /*indices*/) override {
        return {};
    }
    void drawGeometry(const render::Texture& /*texture*/, const render::GeometryRange& /*geometry*/,
                      std::uint32_t /*firstIndex*/, std::uint32_t /*indexCount*/) override {}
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
