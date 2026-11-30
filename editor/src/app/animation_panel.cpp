// Анимации (M6b, решения 4 и 5 плана M6b): заготовка — форма дописывается следующим шагом.

#include "editor_app.hpp"

namespace rccfrg::editor {

bool EditorApp::drawCellSize(const char*, JsonDocument&, std::span<const std::string_view>) {
    return false;
}

bool EditorApp::drawAnimationFrames(JsonDocument&, std::span<const std::string_view>) {
    return false;
}

} // namespace rccfrg::editor
