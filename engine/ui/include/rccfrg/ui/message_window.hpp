#pragma once

#include <rccfrg/audio/audio.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/message.hpp>
#include <rccfrg/gameplay/plugin_host.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/text.hpp>
#include <rccfrg/ui/markup.hpp>
#include <rccfrg/ui/typewriter.hpp>
#include <rccfrg/ui/window_skin.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::ui {

// Размеры — в логических пикселях (лп), скорость — в символах за логический шаг.
struct MessageWindowSettings {
    float charactersPerStep = 0.75f; // 45 символов в секунду
    float fontSize = 26.0f;
    int minLines = 3;
    float margin = 16.0f;   // от краёв безопасной области 1280×720
    float maxWidth = 1100.0f;
    float choiceItemHeight = 56.0f; // пункт выбора — удобная цель для пальца
    int openSteps = 6;              // длительность появления и скрытия окна
};

// Звуки окна: полные пути (как для core::readFile); пустой — без звука.
struct MessageSounds {
    std::string cursor;
    std::string ok;
    std::string cancel;
};

// Разметка с переменными и строками игры, цвета — из скина (или встроенные, если скина нет); теги
// плагинов {p:name} и {p:name:arg} (markup.register, M6c) — у plugins (nullptr — без них).
[[nodiscard]] MarkupContext makeMarkupContext(const gameplay::GameData& game, const gameplay::GameState& state,
                                              const WindowSkin* skin, gameplay::PluginHost* plugins = nullptr);

// Окно сообщений и выбора вариантов (docs/architecture/11-ui.md, 11.4) — представление
// gameplay::MessageModel. Окно — внизу безопасной области, якорь и отступы в лп; над ним слева —
// имя говорящего, справа — выбор. Текст появляется по буквам.
//
// Ввод: «действие» (Enter, кнопка A) или тап — показать весь текст, затем дальше;
// в выборе — курсор стрелками, крестовиной или стиком, «действие» — выбрать, тап по пункту —
// выбрать его, «отмена» (Esc, кнопка B, «Назад») — вариант отмены, если он разрешён.
class MessageWindow final : public gameplay::MessageView {
public:
    // resolveText — ключи "str:" в текст (GameData::text). skin может быть nullptr.
    // Все ссылки должны жить дольше окна.
    MessageWindow(input::Input& input, render::TextRenderer& text, const WindowSkin* skin, MarkupContext markup,
                  std::function<std::string(std::string_view)> resolveText, MessageWindowSettings settings = {});

    // Звуки курсора, выбора и отмены. audio может быть nullptr — тогда тихо.
    void setSounds(audio::AudioSystem* audio, MessageSounds sounds) {
        m_audio = audio;
        m_sounds = std::move(sounds);
    }

    // Масштаб UI и системная безопасная область; nullptr — масштаб 1. Должны жить дольше окна.
    void setMetrics(const render::UiMetrics* metrics) noexcept { m_metrics = metrics; }
    // Кнопка «←» слева от выбора, если отмена разрешена (телефон: жест «Назад» неудобен).
    void setBackButton(bool enabled) noexcept { m_backButton = enabled; }

    // Раскладка в заданной области вместо безопасной области экрана (предпросмотр в редакторе):
    // прямоугольник — в координатах прохода UI, unit — пикселей на лп интерфейса (как у
    // render::computeUiArea). nullopt — как в игре.
    void setArea(std::optional<render::UiArea> area) noexcept {
        m_area = area;
        m_layoutValid = false;
    }
    // Предпросмотр: открытый запрос показывается сразу — окно открыто, текст целиком, выбор на экране.
    void setPreview(bool preview) noexcept { m_preview = preview; }

    void update(gameplay::MessageModel& model) override;
    void draw(render::Renderer& renderer, const gameplay::MessageModel& model, double alpha) override;

    // Для проверок: текст сообщения показан целиком, выбор на экране.
    [[nodiscard]] bool textComplete() const noexcept { return m_typewriter.done(); }

private:
    struct Layout {
        float scale = 0.0f;
        render::RectF window;
        render::RectF speaker;
        render::RectF choices;
        render::RectF back; // кнопка «←»; пустая — нет
        float padX = 0.0f;
        float padY = 0.0f;
        float itemHeight = 0.0f;
        int pixelSize = 0;
        float lineHeight = 0.0f;
        std::vector<render::TextLineRange> lines;
    };

    void sync(const gameplay::MessageModel& model);
    void computeLayout(const render::Viewport& viewport);
    [[nodiscard]] int choiceAt(float windowX, float windowY) const;
    void drawFrame(render::Renderer& renderer, const render::RectF& rect, float opacity);
    void drawText(render::Renderer& renderer, float opacity);
    void drawChoices(render::Renderer& renderer, float opacity);
    void drawBackButton(render::Renderer& renderer, float opacity);
    void drawNextArrow(render::Renderer& renderer, float opacity, double alpha);
    [[nodiscard]] render::Color skinColor(std::string_view name, render::Color fallback) const;
    void play(const std::string& sound, float volume = 1.0f);

    input::Input& m_input;
    render::TextRenderer& m_textRenderer;
    const WindowSkin* m_skin;
    MarkupContext m_markup;
    std::function<std::string(std::string_view)> m_resolve;
    MessageWindowSettings m_settings;
    audio::AudioSystem* m_audio = nullptr;
    MessageSounds m_sounds;

    std::uint64_t m_serial = 0;
    std::string m_speaker;
    MarkedText m_text;
    Typewriter m_typewriter;
    std::vector<std::string> m_choices;
    int m_cancelChoice = -1;
    int m_cursor = 0;

    int m_openness = 0; // 0…openSteps
    std::uint64_t m_ticks = 0;
    float m_lastPointerX = -1.0f;
    float m_lastPointerY = -1.0f;

    // Раскладка с последней отрисовки (нужна вводу для попадания по пунктам).
    Layout m_layout;
    std::uint64_t m_layoutSerial = 0;
    render::Viewport m_layoutViewport;
    render::UiArea m_layoutArea;
    const render::UiMetrics* m_metrics = nullptr;
    std::optional<render::UiArea> m_area;
    bool m_backButton = false;
    bool m_preview = false;
    bool m_layoutValid = false;
};

} // namespace rccfrg::ui
