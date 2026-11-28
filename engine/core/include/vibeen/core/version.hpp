#pragma once

namespace vibeen::core {

// Версия движка в виде "мажор.минор.патч", берётся из project() в корневом CMakeLists.txt.
const char* versionString() noexcept;

} // namespace vibeen::core
