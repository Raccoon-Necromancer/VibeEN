#pragma once

// Типы ресурсов Рендера в реестре (шаг M12c):
//
//   "texture" — render::Texture: PNG декодируется в фоне, текстура создаётся в главном потоке. Вариант — фильтр
//               (textureVariant). Перезагрузка — replaceTexture: номер текстуры прежний, меши и копии Texture
//               рисуют новое изображение.
//   "image"   — render::ImageData: PNG в RGBA в памяти (из мастер-файлов собираются атласы тайлов карт).

#include <rccfrg/core/resources.hpp>
#include <rccfrg/render/renderer.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace rccfrg::render {

// Изображение в памяти (тип "image"). Общий указатель: фоновая работа (сборка атласа) держит пиксели сама —
// перезагрузка заменяет указатель, а не пиксели под ней.
struct ImageData {
    std::shared_ptr<const Image> image;
};

[[nodiscard]] constexpr std::uint32_t textureVariant(TextureFilter filter) noexcept {
    return static_cast<std::uint32_t>(filter);
}

// Зарегистрировать "texture" и "image". Текстуры создаёт и удаляет renderer: он должен жить, пока они в реестре
// (новый рендерер — registerResourceTypes ещё раз; текстуры прежнего к этому времени выгружены).
void registerResourceTypes(core::Resources& resources, Renderer& renderer);

// Тексты ошибок (путь — в начале).
[[nodiscard]] std::string pngDecodeError(const std::string& path);
[[nodiscard]] std::string textureCreateError(const std::string& path);

} // namespace rccfrg::render
