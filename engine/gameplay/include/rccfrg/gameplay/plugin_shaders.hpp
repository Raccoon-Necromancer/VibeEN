#pragma once

// Шейдеры плагинов в игре (шаг M13e, решение 15 плана M13).
//
// Библиотека — шейдеры включённых плагинов проекта с разрешением "shaders" (манифест версии 3, data/plugin.hpp):
// их SPIR-V (plugins/<id>/shaders/<имя>.spv, тип ресурса "shader", render/resources.hpp) и картинки грузятся в фоне
// через кэш ресурсов. Порядок — по списку плагинов проекта, внутри плагина — по манифесту: в этом порядке фильтры
// встают в кадр после фильтров движка.
//
// Состояние — включённые фильтры: команда «Фильтр экрана» и API shaders.* включают их, выключают и меняют параметры
// плавно (за заданное число шагов логики). Фильтры переживают переход между картами и лежат в снимке сохранения.
// Материал (шейдер вида "material") рисует кадр персонажа: его параметры разбираются один раз (MaterialRef).
//
// Шейдер не загрузился или в .spv ошибка компиляции — фильтр и материал не рисуются, причина — в лог один раз (и снова
// после перезагрузки файла). Горячая перезагрузка: реестр ставит новый шейдер на место прежнего — фильтр подхватывает
// его в следующем кадре.

#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/event.hpp>
#include <rccfrg/data/json_writer.hpp>
#include <rccfrg/data/plugin.hpp>
#include <rccfrg/render/filters.hpp>
#include <rccfrg/render/resources.hpp>
#include <rccfrg/render/shader.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

class ResourceCache;
struct GameData;
struct LightingSetup;

// Блок кадра шейдеров (render::ShaderFrame): время в секундах (ticks — логических шагов с начала игры, с долей кадра),
// час по часам игры, окружение и солнце освещения карты (nullptr — белый свет, солнце в зените).
[[nodiscard]] render::ShaderFrame shaderFrame(double ticks, double hour, const LightingSetup* lighting) noexcept;

class PluginShaders {
public:
    // Включённый фильтр в снимке: ID шейдера и значения параметров (JSON-объект), появление уже закончилось.
    struct SavedFilter {
        std::string shader;
        std::string paramsJson = "{}";

        friend bool operator==(const SavedFilter&, const SavedFilter&) = default;
    };
    using Saved = std::vector<SavedFilter>;

    // Материал страницы или плагина: шейдер библиотеки и значения параметров (разобраны заранее — без JSON в кадре).
    struct MaterialRef {
        std::size_t entry = 0;
        std::array<render::ShaderValue, render::kShaderParamCount> values{};
    };

    PluginShaders() = default;
    PluginShaders(const PluginShaders&) = delete;
    PluginShaders& operator=(const PluginShaders&) = delete;

    // Шейдеры плагинов проекта: прежние забываются, включённые фильтры остаются (шейдера больше нет — фильтр снят).
    void load(ResourceCache& resources, const GameData& game);
    // Библиотеки и фильтров нет (редактор без проекта, тесты).
    void clear();

    [[nodiscard]] std::size_t size() const noexcept { return m_entries.size(); }
    [[nodiscard]] const data::PluginShaderDef* def(std::string_view id) const;
    // Шейдер загрузился (или загрузка не удалась): нет ни одного шейдера, который ещё грузится (кадры --frames).
    [[nodiscard]] bool loading() const;

    // --- фильтры ---
    // Команда «Фильтр экрана»; false — шейдера нет или он не фильтр (причина в логе): "wait" не ждёт.
    bool command(const data::ScreenFilterCommand& command);
    // Включить фильтр id с параметрами params (объект; остальные — по умолчанию): появляется за frames шагов.
    // Уже включён — параметры меняются за frames шагов. false — шейдера нет или он не фильтр (в логе).
    bool enable(std::string_view id, const data::JsonDocument& params, int frames);
    // Выключить: гаснет за frames шагов. false — не включён.
    bool disable(std::string_view id, int frames);
    // Параметры включённого фильтра — к значениям params за frames шагов. false — не включён (в логе).
    bool set(std::string_view id, const data::JsonDocument& params, int frames);
    [[nodiscard]] bool enabled(std::string_view id) const;
    // Включённых фильтров (с гаснущими).
    [[nodiscard]] std::size_t activeCount() const noexcept { return m_active.size(); }
    // Шаг логики: появление, угасание, параметры.
    void update() noexcept;
    // Все фильтры сняты (новая игра, титул).
    void reset() noexcept;

    // Фильтры кадра с целью target по порядку библиотеки — в конец out (без выделений памяти, если места хватает):
    // мир — после фильтров движка (Renderer::setWorldFilters), экран — Renderer::setScreenFilters. Шейдер ещё грузится
    // или с ошибкой — пропущен.
    void appendFilters(data::PluginShaderTarget target, std::vector<render::ScreenFilter>& out);

    // --- материалы ---
    // Материал из настройки страницы или плагина; nullopt — шейдера нет или он не материал (причина в логе).
    [[nodiscard]] std::optional<MaterialRef> material(const data::MaterialSetting& setting);
    // Шейдер и параметры материала в кадре; false — шейдер ещё грузится или с ошибкой (рисуется обычный спрайт).
    bool materialParams(const MaterialRef& material, render::Shader& shader, render::ShaderParams& params);

    [[nodiscard]] Saved saved() const;
    // Загрузка: фильтры снимка сразу видны; шейдеров, которых нет, — пропущены (в логе).
    void restore(const Saved& saved);

private:
    using Values = std::array<render::ShaderValue, render::kShaderParamCount>;

    struct Entry {
        data::PluginShaderDef def;
        std::string path; // .spv от корня проекта: для сообщений
        core::Handle<render::ShaderProgram> program;
        std::array<core::Handle<render::Texture>, render::kShaderTextureCount> textures;
        std::uint32_t reportedVersion = 0; // версия программы, ошибка которой уже в логе (+1)
        bool reportedFailure = false; // ресурс не загрузился — в логе
    };

    struct Active {
        std::size_t entry = 0;
        Values values{};
        Values from{};
        Values target{};
        int frames = 0;
        int step = 0;
        float fade = 0.0f;
        float fadeFrom = 0.0f;
        float fadeTarget = 1.0f;
        int fadeFrames = 0;
        int fadeStep = 0;
    };

    [[nodiscard]] std::optional<std::size_t> find(std::string_view id) const;
    [[nodiscard]] Active* active(std::size_t entry);
    // Значения параметров: params поверх base (неверные — в лог, остаются base).
    [[nodiscard]] Values readValues(const Entry& entry, const data::JsonDocument& params, const Values& base) const;
    [[nodiscard]] Values defaults(const Entry& entry) const;
    // Шейдер готов и подходит; ошибка — в лог один раз на версию файла.
    [[nodiscard]] const render::ShaderProgram* ready(Entry& entry);
    [[nodiscard]] render::ShaderParams params(const Entry& entry, const Values& values, float fade) const;

    std::vector<Entry> m_entries;
    std::vector<Active> m_active; // по порядку библиотеки
};

} // namespace rccfrg::gameplay
