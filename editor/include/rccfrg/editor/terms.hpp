#pragma once

// Язык редактора (решение 7 плана M5, решения 5 и 6 плана M7): все надписи — по ключу из таблицы
// editor/lang/<язык>.json рядом с программой, раздел "terms". Сообщения движка, проверки и сборки —
// core::msg (ключ и русский текст в коде), их перевод — раздел "messages" той же таблицы. Таблицу
// берут и окно редактора, и сборщик rccfrg-build (--lang).
//
// Русская таблица — запасная: термина нет в таблице языка — показывается русский, нет и там —
// сам ключ (так пропуски видны сразу). Другой язык добавляется файлом, без правки кода.

#include <rccfrg/core/message.hpp>

#include <array>
#include <string>
#include <string_view>

namespace rccfrg::editor {

// Языки, для которых есть таблица в editor/lang/.
inline constexpr std::string_view kLanguages[] = {"ru", "en"};
[[nodiscard]] bool knownLanguage(std::string_view language) noexcept;
// Название языка на нём самом («Русский», «English») — для меню «Вид → Язык».
[[nodiscard]] std::string_view languageName(std::string_view language) noexcept;

// Загрузить язык language из папки dir ("…/editor/lang/"): русская таблица и поверх неё таблица языка;
// сообщения (раздел "messages") — в core::setMessageTable (у русского — без таблицы: текст из кода).
// false — нет русской таблицы или таблицы языка (тогда язык — русский, насколько он загрузился).
// Указатели tr() прежнего языка после этого недействительны: язык меняется между кадрами.
bool loadLanguage(const std::string& dir, const std::string& language);
// Текущий язык ("ru", "en").
[[nodiscard]] const std::string& currentLanguage();

// Язык системы для первого запуска: русский — "ru", любой другой — "en" (решение 6 плана M7).
[[nodiscard]] std::string systemLanguage();

// Надпись по ключу. Указатель действует до следующей загрузки языка.
[[nodiscard]] const char* tr(const char* key);

// Надпись с подстановкой {0}, {1}… (строки и целые числа).
template <typename... Args> [[nodiscard]] std::string trf(const char* key, const Args&... args) {
    const std::array<std::string, sizeof...(Args)> list{core::detail::messageArg(args)...};
    return core::formatMessage(tr(key), list);
}

// Заголовок окна ImGui: надпись и постоянный ID после "###" (раскладка не зависит от языка).
[[nodiscard]] std::string windowTitle(const char* key, const char* id);

} // namespace rccfrg::editor
