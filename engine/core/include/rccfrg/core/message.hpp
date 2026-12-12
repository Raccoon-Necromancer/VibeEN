#pragma once

// Сообщения для автора игры (решение 5 плана M7): ключ и русский текст — в коде, подстановки {0}…{9}:
//   core::msg("data.noState", "состояния {0} нет в {1}", id, sources.states)
// Перевод — таблица сообщений «ключ → текст» (английская — раздел "messages" файла editor/lang/en.json
// редактора). Плеер таблицу не ставит: его сообщения и лог — по-русски. Ключа нет в таблице — русский
// текст из кода. Текст собирается сразу, на языке таблицы в этот момент: после смены языка редактор
// собирает сообщения заново (проверка проекта, разбор открытых файлов).

#include <array>
#include <concepts>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace rccfrg::core {

using MessageTable = std::unordered_map<std::string, std::string>;

// Поставить таблицу сообщений; nullptr — русский текст из кода. Можно из любого потока: сообщения
// собирает и поток проверки проекта редактора.
void setMessageTable(std::shared_ptr<const MessageTable> table);
// Текущая таблица (nullptr — нет). Номер смены таблицы — messageTableGeneration().
[[nodiscard]] std::shared_ptr<const MessageTable> messageTable();
// Растёт при каждой setMessageTable: кэш с готовыми сообщениями сверяется с ним.
[[nodiscard]] unsigned messageTableGeneration() noexcept;

// Подстановка "{0}"…"{9}" → args[0]…; "{N}" без аргумента остаётся как есть.
[[nodiscard]] std::string formatMessage(std::string_view text, std::span<const std::string> args);

namespace detail {

[[nodiscard]] std::string message(std::string_view key, std::string_view ru, std::span<const std::string> args);

inline std::string messageArg(const std::string& value) {
    return value;
}
inline std::string messageArg(std::string_view value) {
    return std::string(value);
}
inline std::string messageArg(const char* value) {
    return value;
}
template <std::integral T>
    requires(!std::same_as<T, bool> && !std::same_as<T, char>)
std::string messageArg(T value) {
    return std::to_string(value);
}

} // namespace detail

// Сообщение key: перевод из таблицы или ru, с подстановкой args (строки и целые числа).
template <typename... Args>
[[nodiscard]] std::string msg(std::string_view key, std::string_view ru, const Args&... args) {
    const std::array<std::string, sizeof...(Args)> list{detail::messageArg(args)...};
    return detail::message(key, ru, list);
}

} // namespace rccfrg::core
