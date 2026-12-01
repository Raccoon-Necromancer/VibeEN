#pragma once

// Хост плагинов редактора (план M6f, ADR-0005): запускает включённые плагины вида "editor" из списка
// проекта — модули WebAssembly в песочнице (wasm_runtime.hpp) — и даёт им API уровня 3
// (editor_plugin_api.hpp): чтение проекта и выбора, правку одним шагом истории с проверкой движком и
// откатом (решение 8), пункты меню, формы и сообщения (их рисует редактор), свои проверки —
// предупреждения «Проверки» (решение 9). Без окна: этим же пользуются тесты и `--check`.

#include <rccfrg/data/plugin.hpp>
#include <rccfrg/editor/history.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/wasm_runtime.hpp>
#include <rccfrg/gameplay/project_check.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

enum class EditorPluginState : std::uint8_t {
    Disabled, // выключен в списке проекта
    Problem,  // манифест, совместимость или зависимости (как в панели «Плагины»)
    NotBuilt, // нет модуля .wasm — плагин не собран
    Error,    // не загрузился или остановлен после ошибки (ловушка, зацикливание)
    Running,
};

// Пункт меню «Плагины» или проверка плагина.
struct EditorPluginAction {
    std::string id;
    std::string label;
    std::int32_t handler = 0;
};

struct EditorPluginInfo {
    std::string id;
    std::string name;
    EditorPluginState state = EditorPluginState::Disabled;
    std::string error;
    std::vector<EditorPluginAction> menu;
    std::vector<EditorPluginAction> checks;
};

// Окно-форма, которое просит плагин (ui_form).
struct EditorPluginForm {
    std::uint64_t id = 0;
    std::string plugin;
    std::string pluginName;
    std::string title;
    std::vector<data::PluginField> fields;
    JsonDocument values = JsonDocument::object(); // по полям: переданные плагином, остальное — по умолчанию
};

// Сообщение (ui_message) или строка состояния (ui_status) плагина.
struct EditorPluginNotice {
    std::string plugin;
    std::string pluginName;
    std::string text;
};

// Файл данных, который плагин может записать (решение 8): файл проекта, data/**/*.json,
// assets/characters/*.meta.json. Путь — от корня, через «/», без «..».
[[nodiscard]] bool editorPluginWritablePath(std::string_view path, std::string_view projectFileName);

class EditorPluginHost {
public:
    EditorPluginHost(EditorProject& project, History& history, wasm::Limits limits = {});
    ~EditorPluginHost();
    EditorPluginHost(const EditorPluginHost&) = delete;
    EditorPluginHost& operator=(const EditorPluginHost&) = delete;

    // Что выбрано в редакторе (editor_selection): { "map", "event", "page", "section", "record" }.
    using SelectionSource = std::function<JsonDocument()>;
    void setSelectionSource(SelectionSource source) { m_selection = std::move(source); }

    // Запустить включённые плагины редактора из списка проекта (уже запущенные — заново).
    void start();
    // Остановить все (проект закрыт, «Не доверять»).
    void stop();
    [[nodiscard]] bool started() const noexcept { return m_started; }
    // Перезапустить один плагин (кнопка «Перезапустить»; плагин остановлен после ошибки).
    void restart(std::string_view id);
    // Изменились список плагинов в файле проекта (включение, порядок, параметры), plugin.json или модуль
    // .wasm на диске — затронутые плагины перезапускаются. Проверяет не чаще раза в interval. true —
    // что-то перезапущено (проверку проекта стоит повторить).
    bool poll(std::chrono::milliseconds interval = std::chrono::milliseconds(1000));

    // Плагины редактора из списка проекта (по порядку списка).
    [[nodiscard]] const std::vector<EditorPluginInfo>& plugins() const noexcept { return m_infos; }
    [[nodiscard]] const EditorPluginInfo* plugin(std::string_view id) const;

    // Пункт меню «плагин.пункт». false — нет такого или плагин не работает (текст в error).
    bool runMenuItem(std::string_view plugin, std::string_view item, std::string* error = nullptr);

    // Формы и сообщения, которые плагины просили показать с прошлого вызова.
    [[nodiscard]] std::vector<EditorPluginForm> takeForms();
    // Ответ формы: значения или nullopt — «Отмена».
    void answerForm(std::uint64_t id, const std::optional<JsonDocument>& values);
    [[nodiscard]] std::vector<EditorPluginNotice> takeMessages();
    // Последняя строка состояния плагинов (пусто — нет).
    [[nodiscard]] const std::optional<EditorPluginNotice>& status() const noexcept { return m_status; }

    // Проверки работающих плагинов — предупреждения (EditorProject::setWarningSource).
    [[nodiscard]] std::vector<gameplay::ProjectIssue> runChecks();

    struct Plugin; // загруженный плагин — в editor_plugin_host.cpp

private:
    friend struct HostApi;
    void load(Plugin& plugin);
    void stopPlugin(Plugin& plugin, const std::string& error);
    bool invoke(Plugin& plugin, std::int32_t handler, const std::string& argument);
    void syncInfo(const Plugin& plugin);
    [[nodiscard]] Plugin* find(std::string_view id);
    [[nodiscard]] std::string listSignature();

    EditorProject& m_project;
    History& m_history;
    std::unique_ptr<wasm::Runtime> m_runtime;
    std::vector<std::unique_ptr<Plugin>> m_plugins;
    std::vector<EditorPluginInfo> m_infos;
    SelectionSource m_selection;
    bool m_started = false;
    std::string m_signature;
    std::chrono::steady_clock::time_point m_lastPoll{};
    std::vector<EditorPluginForm> m_newForms;
    struct PendingForm {
        std::string plugin;
        std::int32_t handler = 0;
        std::uint64_t generation = 0;
    };
    std::vector<std::pair<std::uint64_t, PendingForm>> m_pendingForms;
    std::uint64_t m_nextForm = 1;
    std::vector<EditorPluginNotice> m_messages;
    std::optional<EditorPluginNotice> m_status;
};

} // namespace rccfrg::editor
