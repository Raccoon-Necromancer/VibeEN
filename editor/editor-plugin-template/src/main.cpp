// Плагин редактора «{{name}}» ({{id}}).
//
// Собирается в {{id}}.wasm кнопкой «Собрать» в панели «Плагины» (нужен wasi-sdk) — редактор перезапускает
// плагин сам. Описание API — SDK рядом с редактором: editor/plugin-sdk/include/rccfrg/editor_plugin.hpp
// (подсказки в VS Code и других редакторах кода — через compile_flags.txt, его пишет «Собрать»).
// Параметры — "params" в plugin.json, значения — в панели «Плагины»; что плагину можно — "permissions".

#include <rccfrg/editor_plugin.hpp>

#include <string>
#include <vector>

namespace ed = rccfrg::editor;

namespace {

constexpr const char* kSystem = "data/database/system.json";

// «Плагины → {{name}} → Золото на старте…»: форма, затем правка одним шагом истории (Ctrl+Z отменяет).
void startGold() {
    const std::optional<ed::Json> system = ed::project::read(kSystem);
    const int gold = system ? system->value("gold", 0) : 0;
    const ed::Json fields = ed::Json::parse(R"([
        { "id": "gold", "type": "int", "label": "Золото на старте", "min": 0, "max": 9999999 }
    ])");
    ed::ui::form("Золото на старте", fields, ed::Json{{"gold", gold}}, [](const std::optional<ed::Json>& values) {
        if (!values) {
            return; // «Отмена»
        }
        const ed::Result result = ed::project::edit("золото на старте", [&](ed::Edit& edit) {
            ed::Json document = ed::project::read(kSystem).value_or(ed::Json::object());
            document["gold"] = values->value("gold", 0);
            edit.write(kSystem, document);
        });
        if (!result) {
            // Движок нашёл в данных новую ошибку — правка отменена целиком.
            ed::ui::message("Не вышло: " + result.message);
        } else {
            ed::ui::status("золото на старте — " + std::to_string(values->value("gold", 0)));
        }
    });
}

// Проверка: предупреждение у предмета без описания (щелчок в «Проверке» открывает его форму).
void checkDescriptions(std::vector<ed::checks::Issue>& issues) {
    if (!ed::params().value("checkDescriptions", true)) {
        return;
    }
    const ed::Json items = ed::project::records("items");
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (ed::project::text(items[i].value("description", std::string())).empty()) {
            issues.push_back({"data/database/items.json", "items[" + std::to_string(i) + "].description",
                              "у предмета нет описания"});
        }
    }
}

void start() {
    ed::menu::add("start-gold", "Золото на старте…", startGold);
    ed::checks::add("descriptions", "Описания предметов", checkDescriptions);
    ed::log("загружен");
}

} // namespace

RCCFRG_EDITOR_PLUGIN(start)
