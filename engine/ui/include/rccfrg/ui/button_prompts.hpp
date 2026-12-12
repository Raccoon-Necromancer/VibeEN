#pragma once

// Значки клавиш и кнопок — подсказки по устройству (M16e, решение 12 плана M16).
//
// Вид значков (PromptStyle) — по настройке игрока «Подсказки кнопок» (data::ButtonHints) и последнему устройству ввода:
// клавиатура — клавиша с подписью по раскладке (input::keyLabel, SDL_GetKeyName), геймпад — по семейству
// (input::GamepadFamily: Xbox — A B X Y, PlayStation — ✕ ○ □ △, Nintendo — B A Y X по положению, общий — точка на месте
// кнопки), экранный геймпад — его кнопки. Значок действия — по текущей раскладке (input::Bindings): клавиатура — первая
// переназначаемая клавиша (нет — вторая, нет — системная), геймпад — кнопка действия (нет — системная: Start у «меню»,
// крестовина у направлений), экранный геймпад — «действие», «отмена», «бег», «≡» и крестовина.
//
// Рисует движок полями расстояний, как значки экранного геймпада: одна текстура SDF (R8) со всеми формами и знаками,
// край — порогом поля (Renderer::drawSdf), значок чёткий при любом размере. Клавиша и «таблетка» плечевой кнопки
// растягиваются по ширине подписи (три части: края — из клетки, середина — растянутый столбец). Подписи — шрифтом
// интерфейса (render::TextRenderer).
//
// Свой лист проекта («Графика → Подсказки кнопок», data::ProjectDef::buttonPrompts) заменяет любой значок: PNG из
// клеток cell×cell, kPromptSheetColumns × kPromptSheetRows. Строки — Xbox, PlayStation, Nintendo, общий геймпад
// (столбцы — кнопки по promptSheetButtons), экранный геймпад (столбцы — kTouchColumns) и клавиатура (столбец 0 —
// подложка клавиши под подпись, растягивается так же; 1–4 — стрелки ↑ → ↓ ←). Прозрачная клетка — значок движка
// (promptSheetFilled).

#include <rccfrg/core/resources.hpp>
#include <rccfrg/data/project.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/render/text.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::ui {

// Чьи значки.
enum class PromptStyle : std::uint8_t { Keyboard, Xbox, PlayStation, Nintendo, Generic, Touch };

// "keyboard", "xbox", "playstation", "nintendo", "generic", "touch".
[[nodiscard]] std::string_view promptStyleName(PromptStyle style) noexcept;

// По имени; nullopt — нет такого.
[[nodiscard]] std::optional<PromptStyle> promptStyleFromName(std::string_view name) noexcept;

// Вид значков: настройка игрока, последнее устройство, семейство последнего геймпада. «Авто» и «скрыть» — по
// устройству.
[[nodiscard]] PromptStyle promptStyle(data::ButtonHints hints, input::Device device,
                                      input::GamepadFamily family) noexcept;

// Форма значка.
enum class PromptShape : std::uint8_t {
    None, // значка нет (у действия нет клавиши или кнопки на этом устройстве)
    Disc, // круглая кнопка геймпада
    Keycap, // клавиша с подписью (растягивается)
    Pill, // плечевая кнопка, курок и прочие — «таблетка» с подписью (растягивается)
    Dpad, // крестовина геймпада
    TouchDisc, // кнопка экранного геймпада
    TouchDpad, // крестовина экранного геймпада
};

// Знак на форме.
enum class PromptMark : std::uint8_t {
    None,
    A,
    B,
    X,
    Y,
    PsCross,
    PsCircle,
    PsSquare,
    PsTriangle,
    DotSouth, // общий геймпад: четыре кнопки ромбом, нужная — закрашена
    DotEast,
    DotWest,
    DotNorth,
    Plus,
    Minus,
    Lines, // ≡ (Menu у Xbox, «≡» экранного геймпада)
    View, // два квадрата (View у Xbox)
    Check, // «действие» экранного геймпада
    Cross, // «отмена» экранного геймпада
    Dash, // «бег» экранного геймпада
    ArrowUp, // стрелка клавиши; на крестовине — треугольник нажатого направления
    ArrowRight,
    ArrowDown,
    ArrowLeft,
};

// Значок: форма, знак, подпись шрифтом и цвета; клетка значка в раскладке своего листа проекта (sheetRow, sheetColumn;
// −1 — у значка клетки нет). ButtonPrompts оставляет клетку, только если лист её занял: тогда значок — из листа.
struct PromptIcon {
    PromptShape shape = PromptShape::None;
    PromptMark mark = PromptMark::None;
    std::string label;
    render::Color fill;
    render::Color ink;
    int sheetRow = -1;
    int sheetColumn = -1;

    [[nodiscard]] bool empty() const noexcept { return shape == PromptShape::None; }
    // Растягивается по ширине подписи.
    [[nodiscard]] bool stretches() const noexcept { return shape == PromptShape::Keycap || shape == PromptShape::Pill; }
    friend bool operator==(const PromptIcon& a, const PromptIcon& b) noexcept {
        const auto same = [](const render::Color& x, const render::Color& y) {
            return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a;
        };
        return a.shape == b.shape && a.mark == b.mark && a.label == b.label && same(a.fill, b.fill) &&
               same(a.ink, b.ink) && a.sheetRow == b.sheetRow && a.sheetColumn == b.sheetColumn;
    }
};

// --- раскладка своего листа ---

inline constexpr int kPromptSheetRows = 6;
inline constexpr int kPromptRowXbox = 0;
inline constexpr int kPromptRowPlayStation = 1;
inline constexpr int kPromptRowNintendo = 2;
inline constexpr int kPromptRowGeneric = 3;
inline constexpr int kPromptRowTouch = 4;
inline constexpr int kPromptRowKeyboard = 5;
// Строка экранного геймпада: «действие», «отмена», «бег», «≡», ↑ → ↓ ←.
inline constexpr int kTouchColumns = 8;
// Строка клавиатуры: подложка клавиши, ↑ → ↓ ←.
inline constexpr int kKeyboardColumns = 5;
// Кнопки геймпада по столбцам листа: лицевые (нижняя, правая, левая, верхняя), плечевые и курки, стики, Back, Start,
// Guide, Misc1, лопатки, тачпад, крестовина ↑ → ↓ ←.
[[nodiscard]] std::span<const input::PadButton> promptSheetButtons() noexcept;
[[nodiscard]] int promptSheetColumns() noexcept;
// Какие клетки листа заняты (хотя бы один непрозрачный пиксель): по строке на ряд, kPromptSheetRows × столбцов.
[[nodiscard]] std::vector<std::uint8_t> promptSheetFilled(const render::Image& image, int cell);

// --- значки ---

// Значок кнопки геймпада в виде style (Xbox, PlayStation, Nintendo, Generic); пусто — у вида нет такой кнопки.
[[nodiscard]] PromptIcon buttonIcon(PromptStyle style, input::PadButton button);
// Значок клавиши (подпись — по раскладке клавиатуры, сокращённая: «Shift» вместо «Left Shift»).
[[nodiscard]] PromptIcon keyIcon(SDL_Scancode key);
// Подпись клавиши на значке.
[[nodiscard]] std::string promptKeyLabel(SDL_Scancode key);
// Значок текстом — для лога и проверок: подпись или знак («A», «✕», «↑», «≡»…).
[[nodiscard]] std::string promptIconText(const PromptIcon& icon);
// Значок действия на виде style по раскладке bindings (без своего листа). Пусто — нет клавиши или кнопки.
[[nodiscard]] PromptIcon actionIcon(PromptStyle style, input::ActionId action, const input::Bindings& bindings);
// Значки движка ряда листа вида style по порядку столбцов (предпросмотр «Графика → Подсказки кнопок»): у клавиатуры —
// клавиша с подписью «Space» (столбец 0 — подложка клавиши) и стрелки.
[[nodiscard]] std::vector<PromptIcon> promptSheetIcons(PromptStyle style);

// Значки подсказок: вид по настройке игрока, текстура форм, свой лист проекта. Один на игру (плеер), у предпросмотров
// редактора — свой. Рисует в проходе интерфейса. Рендер, которым рисовали, должен жить дольше: текстуру форм значки
// удаляют сами.
class ButtonPrompts {
public:
    ButtonPrompts() = default;
    ~ButtonPrompts();
    ButtonPrompts(const ButtonPrompts&) = delete;
    ButtonPrompts& operator=(const ButtonPrompts&) = delete;

    // Настройка игрока «Подсказки кнопок».
    void setHints(data::ButtonHints hints) noexcept { m_hints = hints; }
    [[nodiscard]] data::ButtonHints hints() const noexcept { return m_hints; }
    // Видна ли строка подсказок (настройка — не «скрыть»).
    [[nodiscard]] bool barVisible() const noexcept { return m_hints != data::ButtonHints::Hidden; }
    // Вид значков сейчас (по вводу).
    [[nodiscard]] PromptStyle style(const input::Input& input) const noexcept;

    // Действие по имени: встроенное ("ok", "pageUp") или действие плагина ("camera.snap") — через lookup.
    void setActionLookup(std::function<std::optional<input::ActionId>(std::string_view)> lookup) {
        m_lookup = std::move(lookup);
    }
    [[nodiscard]] std::optional<input::ActionId> findAction(std::string_view name) const;

    // Свой лист: текстура (живёт дольше значков), клетка и занятые клетки (promptSheetFilled). Пустая текстура — без
    // листа.
    void setSheet(render::Texture texture, int cell, std::vector<std::uint8_t> filled);
    [[nodiscard]] bool hasSheet() const noexcept { return m_sheet.valid(); }

    // Значок действия (actionIcon); клетка своего листа остаётся у значка, только если лист её занял.
    [[nodiscard]] PromptIcon icon(PromptStyle style, input::ActionId action, const input::Bindings& bindings) const;
    // То же для готового значка (buttonIcon, keyIcon).
    [[nodiscard]] PromptIcon withSheet(PromptIcon icon) const;

    // Ширина значка высотой height пикселей (подпись — шрифтом text; nullptr — без подписи).
    [[nodiscard]] float width(const PromptIcon& icon, float height, render::TextRenderer* text) const;
    // Нарисовать значок в прямоугольнике target (пиксели прохода UI; ширина — width).
    void draw(render::Renderer& renderer, render::TextRenderer* text, const PromptIcon& icon,
              const render::RectF& target, float opacity = 1.0f);

private:
    bool ensureArt(render::Renderer& renderer);
    [[nodiscard]] bool sheetFilled(int row, int column) const noexcept;

    data::ButtonHints m_hints = data::ButtonHints::Auto;
    std::function<std::optional<input::ActionId>(std::string_view)> m_lookup;
    render::Renderer* m_renderer = nullptr; // кто создал текстуру форм (удаляет её)
    render::Texture m_art;
    bool m_artFailed = false;
    render::Texture m_sheet;
    int m_sheetCell = 0;
    std::vector<std::uint8_t> m_sheetFilled;
};

// Свой лист значков проекта ("buttonPrompts" в game.rccfrg): текстура из реестра ресурсов (жива, пока жив хэндл; при
// горячей перезагрузке реестр обновляет её на месте) и занятые клетки. Не прочитался — error, текстура пустая.
struct PromptSheet {
    core::Handle<render::Texture> texture;
    std::vector<std::uint8_t> filled;
    int cell = 0;
    std::string error;

    [[nodiscard]] bool ready() const noexcept { return texture.ready() && error.empty(); }
    [[nodiscard]] int count() const noexcept; // занятых клеток
};
// Лист PNG image (путь проекта) с клеткой cell пикселей.
[[nodiscard]] PromptSheet loadPromptSheet(core::Resources& resources, const data::ProjectPaths& paths,
                                          const std::string& image, int cell);
// Поставить лист значкам: не прочитанный — значки движка.
void setPromptSheet(ButtonPrompts& prompts, const PromptSheet& sheet);

// --- строка подсказок (M16e) ---

// Высота строки подсказок, лп интерфейса: экраны и окно сообщений оставляют под неё место, пока она видна
// (ButtonPrompts::barVisible) — от этого зависит только настройка игрока, а не устройство.
inline constexpr float kHintBarHeight = 38.0f;

// Пункт строки: значки действий подряд («Q E Персонаж») и подпись.
struct HintItem {
    std::vector<input::ActionId> actions;
    std::string label;
};

// Пункты, которые видны на устройстве сейчас, с их значками: у пункта без единого значка (листание на экранном
// геймпаде) — пусто.
struct HintEntry {
    std::vector<PromptIcon> icons;
    std::string label;
};
[[nodiscard]] std::vector<HintEntry> hintEntries(const ButtonPrompts& prompts, const input::Input& input,
                                                 std::span<const HintItem> items);

// Строка подсказок в прямоугольнике rect (пиксели прохода UI): пункты по порядку (главные — первыми) прижаты к правому
// краю на тёмной подложке; не помещаются все — уходят последние. unit — пикселей на лп. Возвращает ширину нарисованного
// (0 — ничего).
float drawHintBar(render::Renderer& renderer, render::TextRenderer* text, ButtonPrompts& prompts,
                  std::span<const HintEntry> entries, const render::RectF& rect, float unit, float opacity = 1.0f);

// Поле расстояний форм и знаков значков: один байт на пиксель (render::kSdfEdge — контур, внутри — больше).
struct PromptArt {
    int width = 0;
    int height = 0;
    int cell = 0;
    std::vector<std::uint8_t> field;
};
[[nodiscard]] PromptArt makePromptArt();

} // namespace rccfrg::ui
