#pragma once

// Инспектор по описанию типа (шаг M12e): поля документа JSON рисуются по описанию (core/reflect.hpp) — вид поля
// и атрибуты решают, какой виджет: флажок, число с пределами и шагом, строка, файл (core::asset), список значений
// перечисления, узел вложенной структуры. Здесь — чтение и запись значений документа без интерфейса; рисует
// EditorApp::drawInspector (editor/src/app/inspector.cpp).

#include <rccfrg/core/reflect.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/data/reflect_json.hpp>
#include <rccfrg/editor/json_utils.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace rccfrg::editor {

// Простые поля окна «Свойства карты» (пилот инспектора): имя, музыка, фон боя, зацикливание, шаги до встречи. Размер,
// группы встреч, тайлмапы слоёв, погода и слои параллакса — свои виджеты.
struct MapProperties {
    std::string name;
    std::string music;
    std::string battleBackground;
    data::MapLoop loop = data::MapLoop::None;
    int encounterSteps = 30;
};
RCCFRG_REFLECT(MapProperties,
               RCCFRG_FIELD(name, core::label("props.name"), core::hint("props.nameHint"), core::translatable()),
               RCCFRG_FIELD(music, core::label("props.music"), core::hint("props.musicHint"),
                            core::asset("assets/audio/music"), core::omitDefault()),
               RCCFRG_FIELD(battleBackground, core::label("props.battleBackground"),
                            core::hint("props.battleBackgroundHint"), core::asset("assets/battlebacks"),
                            core::omitDefault()),
               RCCFRG_FIELD(loop, core::label("props.loop"), core::hint("props.loopHint")),
               RCCFRG_FIELD(encounterSteps, core::key("encounters.steps"), core::label("props.encounterSteps"),
                            core::hint("props.encounterStepsHint"), core::range(1, 9999)))

// Значение поля в документе по его пути JSON (core::key); поля нет или оно не того вида — значение из defaults
// (объект описанного типа; nullptr — пусто).
[[nodiscard]] core::Value documentValue(const JsonDocument& document, const core::FieldInfo& field,
                                        const void* defaults);
// Вложенный объект поля-структуры (нет — nullptr).
[[nodiscard]] const JsonDocument* documentObject(const JsonDocument& document, const core::FieldInfo& field);

// Записать значение поля по пути path (путь JSON через точку, у вложенного — с путём структуры): число зажимается в
// пределы core::range, пустая строка с core::omitDefault убирает поле (и опустевшие объекты пути). false — значение
// то же или не того вида: документ не менялся.
bool setDocumentValue(JsonDocument& document, std::string_view path, const core::FieldInfo& field,
                      const core::Value& value);

// Ключи объекта — в порядке полей описания type (и во вложенных структурах); ключей, которых нет в описании, —
// после них, как были. Правка инспектора дописывает новое поле в конец — так файл читается, как написан руками.
void orderLike(JsonDocument& document, const core::TypeInfo& type);
// Дробные числа без дробной части — целыми (документ из data::toJson: 20.0 → 20).
void wholeNumbers(JsonDocument& document);

// Документ объекта описанного типа (data::toJson): ключи — в порядке описания, поля со значением core::absent не
// пишутся, дробные без дробной части — целыми.
template <core::Reflected T> [[nodiscard]] JsonDocument reflectedDocument(const T& object) {
    JsonDocument document = JsonDocument::parse(data::toJson(object).dump());
    orderLike(document, core::typeInfo<T>());
    wholeNumbers(document);
    return document;
}
// Объект описанного типа из документа (поля, которых нет, — по умолчанию); не разбирается — пусто.
template <core::Reflected T> [[nodiscard]] std::optional<T> reflectedObject(const JsonDocument& document) {
    return data::fromJson<T>(nlohmann::json::parse(document.dump()), "inspector").value;
}

} // namespace rccfrg::editor
