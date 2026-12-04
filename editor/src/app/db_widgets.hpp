#pragma once

// Общие помощники полей форм базы данных (database_fields.cpp, battle_fields.cpp).

#include <rccfrg/editor/json_utils.hpp>

#include <imgui.h>

#include <span>
#include <string>
#include <string_view>

namespace rccfrg::editor {

// Число в JSON: целое, если без дробной части (файлы остаются как написанные руками: 18, а не 18.0).
[[nodiscard]] JsonDocument numberValue(double value);
[[nodiscard]] double numberOr(const JsonDocument& object, std::string_view key, double fallback);
// Список строк-значений с надписями по терминам prefix + значение.
bool valueCombo(const char* label, const char* prefix, std::span<const char* const> values, std::string& value);
bool paramCombo(const char* label, std::string& param);
bool removeButton();
// Подсказка бледным текстом с переносом по ширине окна.
void hintText(const char* text);
// Есть ли термин key (иначе tr() вернёт сам ключ).
[[nodiscard]] bool hasTerm(const char* key);
// «(?)» с подсказкой при наведении — на той же строке.
void helpMarker(const char* text);
// Область формы с прокруткой по горизонтали (M9a): то, что шире окна (картинки, ряды полей), прокручивается,
// а текст переносится по видимой ширине, а не по ширине содержимого — иначе однажды широкое содержимое
// растягивает перенесённый текст навсегда. Закрывается endScrollArea() — всегда, как ImGui::EndChild().
bool beginScrollArea(const char* id, ImVec2 size, ImGuiChildFlags flags = ImGuiChildFlags_None);
void endScrollArea();

} // namespace rccfrg::editor
