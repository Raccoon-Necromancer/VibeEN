#pragma once

// Термины интерфейса редактора (решение 7 плана M5): все надписи — по ключу из таблицы
// editor/lang/<язык>.json рядом с программой. Другой язык добавляется файлом, без правки кода.
// Ключа нет в таблице — показывается сам ключ (так пропуски видны сразу).

#include <string>

namespace rccfrg::editor {

// Загрузить таблицу языка language из папки dir ("…/editor/lang/"). false — файла нет или он с ошибкой.
bool loadTerms(const std::string& dir, const std::string& language);

// Надпись по ключу. Указатель действует до следующей загрузки таблицы.
[[nodiscard]] const char* tr(const char* key);

// Надпись с подстановкой {0}, {1}…
[[nodiscard]] std::string trf(const char* key, const std::string& a0, const std::string& a1 = {},
                              const std::string& a2 = {});

// Заголовок окна ImGui: надпись и постоянный ID после "###" (раскладка не зависит от языка).
[[nodiscard]] std::string windowTitle(const char* key, const char* id);

} // namespace rccfrg::editor
