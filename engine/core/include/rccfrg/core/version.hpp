#pragma once

namespace rccfrg::core {

// Версия движка в виде "мажор.минор.патч", берётся из project() в корневом CMakeLists.txt.
const char* versionString() noexcept;

} // namespace rccfrg::core
