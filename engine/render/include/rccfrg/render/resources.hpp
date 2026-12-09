#pragma once

// Типы ресурсов Рендера в реестре (шаг M12c):
//
//   "texture" — render::Texture: PNG декодируется в фоне, текстура создаётся в главном потоке. Вариант — фильтр
//               (textureVariant). Перезагрузка — replaceTexture: номер текстуры прежний, меши и копии Texture
//               рисуют новое изображение.
//   "image"   — render::ImageData: PNG в RGBA в памяти (из мастер-файлов собираются атласы тайлов карт).
//   "shader"  — render::ShaderProgram (M13e): шейдер плагина из файла .spv (shader.hpp). Файл без SPIR-V (ошибка
//               компиляции) — программа без шейдера с текстом ошибки, а не ошибка ресурса: горячая перезагрузка
//               такого файла отключает прежний шейдер, исправленный — возвращает. Перезагрузка — новый шейдер на месте
//               прежнего (version растёт).

#include <rccfrg/core/resources.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/shader.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace rccfrg::render {

// Изображение в памяти (тип "image"). Общий указатель: фоновая работа (сборка атласа) держит пиксели сама —
// перезагрузка заменяет указатель, а не пиксели под ней.
struct ImageData {
    std::shared_ptr<const Image> image;
};

// Шейдер плагина (тип "shader").
struct ShaderProgram {
    Shader shader; // нет — ошибка компиляции или создания (error)
    ShaderKind kind = ShaderKind::Filter; // вид из файла
    std::string error;
    std::uint32_t version = 0; // растёт с каждой перезагрузкой
};

[[nodiscard]] constexpr std::uint32_t textureVariant(TextureFilter filter) noexcept {
    return static_cast<std::uint32_t>(filter);
}

// Зарегистрировать "texture", "image" и "shader". Текстуры создаёт и удаляет renderer: он должен жить, пока они в
// реестре (новый рендерер — registerResourceTypes ещё раз; текстуры прежнего к этому времени выгружены).
void registerResourceTypes(core::Resources& resources, Renderer& renderer);

// Тексты ошибок (путь — в начале).
[[nodiscard]] std::string pngDecodeError(const std::string& path);
[[nodiscard]] std::string textureCreateError(const std::string& path);

} // namespace rccfrg::render
