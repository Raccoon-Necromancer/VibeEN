#pragma once

// Общая основа экранов меню и магазина (внутренний заголовок модуля UI).

#include <rccfrg/data/database.hpp>
#include <rccfrg/gameplay/party.hpp>
#include <rccfrg/render/renderer.hpp>
#include <rccfrg/ui/screens.hpp>
#include <rccfrg/ui/selectable_list.hpp>
#include <rccfrg/ui/ui_kit.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::ui::detail {

// Размеры в лп интерфейса.
inline constexpr float kMargin = 16.0f; // от краёв области интерфейса
inline constexpr float kGap = 10.0f; // между окнами
inline constexpr float kRow = 52.0f; // строка списка — удобная цель для пальца
inline constexpr float kFont = 24.0f;
inline constexpr float kSmallFont = 20.0f;
inline constexpr float kTitleFont = 28.0f;
inline constexpr float kIcon = 32.0f;
inline constexpr float kScrollColumn = 58.0f; // колонка кнопок ▲/▼ у прокручиваемого списка
// Экранная кнопка «←» — там же, где «≡» на карте: отступ 12 лп, 64×44 лп. Окна экранов с ней
// начинаются правее (kBackShift).
inline constexpr float kButtonMargin = 12.0f;
inline constexpr float kButtonWidth = 64.0f;
inline constexpr float kButtonHeight = 44.0f;
inline constexpr float kBackShift = kButtonMargin + kButtonWidth + kButtonMargin - kMargin;

class ScreenScene;

// Страница экрана: главное меню, предметы, снаряжение… Экран показывает верхнюю страницу.
class Page {
public:
    virtual ~Page() = default;
    virtual void update(ScreenScene& screen) = 0;
    virtual void draw(const UiPainter& painter, ScreenScene& screen) = 0;
    // Страница снова сверху (закрылась та, что была над ней).
    virtual void resume(ScreenScene& /*screen*/) {}
    // Окно поверх предыдущей страницы (выбор персонажа, количество): та рисуется под ним.
    [[nodiscard]] virtual bool overlay() const { return false; }
};

// Окно со списком: рамка, пункты, курсор, стрелки прокрутки.
class ListWindow {
public:
    // Задать место (лп интерфейса), число пунктов, высоту строки и колонки; строк видно — сколько
    // помещается по высоте.
    void layout(const ScreenScene& screen, const render::RectF& rect, int count, float rowHeight = kRow,
                int columns = 1);
    [[nodiscard]] render::RectF rect() const noexcept { return m_rect; }
    [[nodiscard]] render::RectF content(const ScreenScene& screen) const;
    [[nodiscard]] int index() const noexcept { return m_list.index(); }
    void setIndex(int index) { m_list.setIndex(index); }
    void restoreIndex(int index) { m_list.restoreIndex(index); }
    [[nodiscard]] int count() const noexcept { return m_list.count(); }
    [[nodiscard]] SelectableList& list() noexcept { return m_list; }

    // Ввод (только если active); курсор сдвинулся — звук курсора.
    ListResult update(ScreenScene& screen, bool active);
    // drawItem(index, прямоугольник пункта в пикселях). showCursor — рисовать курсор (у
    // неактивного списка — приглушённый).
    void draw(const UiPainter& painter, ScreenScene& screen, bool active,
              const std::function<void(int, const render::RectF&)>& drawItem, bool showCursor = true) const;

    // Список не помещается: справа кнопки ▲/▼ (листать страницами пальцем, если свайп неудобен).
    [[nodiscard]] bool scrollable() const noexcept { return m_scrollable; }
    // Без рамки окна и её отступов (полоса кнопок в бою). По умолчанию — с рамкой.
    void setFramed(bool framed) noexcept { m_framed = framed; }

private:
    [[nodiscard]] render::RectF upButton(const ScreenScene& screen) const;
    [[nodiscard]] render::RectF downButton(const ScreenScene& screen) const;

    render::RectF m_rect;
    float m_rowHeight = kRow;
    bool m_scrollable = false;
    bool m_framed = true;
    SelectableList m_list;
};

// В строках списка те же вещи в том же порядке (вид и ID; количество и цена могут быть другими). Если нет —
// выделение первым тапом было у прежней вещи в той строке, и экран сбрасывает его (forgetTapSelection):
// сам список заметит только другое число строк.
template <typename Entry> [[nodiscard]] bool sameItems(const std::vector<Entry>& a, const std::vector<Entry>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const Entry& x, const Entry& y) { return x.kind == y.kind && x.id == y.id; });
}

// Название, описание, иконка и цена предмета или снаряжения.
struct ItemInfo {
    std::string name;
    std::string description;
    int icon = -1;
    int price = 0;
    bool exists = false;
};

// Экран поверх карты со стеком страниц: появляется и гаснет, затемняет карту.
class ScreenScene : public scene::Scene {
public:
    explicit ScreenScene(const ScreenEnv& env) : m_env(env) {}

    void update() final;
    void draw(render::Renderer& renderer, double alpha) final;
    [[nodiscard]] bool isOpaque() const override { return m_opaque; }

    void pushPage(std::unique_ptr<Page> page);
    // Убрать верхнюю страницу; последнюю — закрыть экран.
    void popPage();
    void close();
    [[nodiscard]] bool closing() const noexcept { return m_closing; }

    [[nodiscard]] const ScreenEnv& env() const noexcept { return m_env; }
    [[nodiscard]] const UiContext& ui() const noexcept { return m_env.ui; }
    [[nodiscard]] const input::Input& input() const noexcept { return m_env.ui.input; }
    [[nodiscard]] gameplay::Party party() const { return {m_env.state, m_env.game.database}; }
    [[nodiscard]] const data::Database& db() const noexcept { return m_env.game.database; }

    // Область интерфейса с последней отрисовки и её размер в лп интерфейса.
    [[nodiscard]] const render::UiArea& area() const noexcept { return m_area; }
    [[nodiscard]] float width() const noexcept { return m_area.width > 0.0f ? m_area.logicalWidth() : 1280.0f; }
    [[nodiscard]] float height() const noexcept { return m_area.height > 0.0f ? m_area.logicalHeight() : 720.0f; }
    // Прямоугольник в лп интерфейса → пиксели прохода UI.
    [[nodiscard]] render::RectF toPixels(const render::RectF& logical) const noexcept;
    [[nodiscard]] ListGeometry geometry(const render::RectF& contentLogical, float rowHeightLogical) const;
    // Тап или щелчок в прямоугольнике (лп интерфейса) в этом шаге — для кнопок.
    [[nodiscard]] bool tapped(const render::RectF& logical) const;

    [[nodiscard]] std::uint64_t ticks() const noexcept { return m_ticks; }
    // 0…1 — «дыхание» курсора.
    [[nodiscard]] float pulse() const noexcept;

    // Текст по ключу строк проекта или встроенный запасной.
    [[nodiscard]] std::string term(std::string_view key, std::string_view fallback) const;
    [[nodiscard]] std::string text(std::string_view keyOrText) const { return m_env.game.text(keyOrText); }
    [[nodiscard]] std::string paramName(data::Param param) const;
    [[nodiscard]] std::string currency() const;
    [[nodiscard]] ItemInfo item(data::ItemKind kind, int id) const;
    // «Набор «Лесной наряд»: 2/3» — набор вещи и сколько его вещей надето на actor (nullptr — без
    // персонажа: «вещей 3»); пусто — вещь не из набора.
    [[nodiscard]] std::string setNote(data::ItemRef item, const gameplay::ActorState* actor) const;
    // Справка вещи: описание и набор.
    [[nodiscard]] std::string itemHelp(data::ItemRef item, const gameplay::ActorState* actor = nullptr) const;
    [[nodiscard]] std::string actorName(int actorId) const;

    // Кнопка «←» (экранные кнопки включены): прямоугольник в пикселях прохода UI.
    [[nodiscard]] render::RectF backButton() const;
    [[nodiscard]] bool hasBackButton() const noexcept {
        return m_env.ui.touchButtons && (!m_keepRoot || m_pages.size() > 1);
    }

    void playCursor() const { ui().play(ui().sounds.cursor); }
    void playOk() const { ui().play(ui().sounds.ok); }
    void playCancel() const { ui().play(ui().sounds.cancel); }
    // «Нельзя»: звук ошибки (или отмены, если его нет) и строка в лог — по ней видно отказ в logcat.
    void playError() const;
    void playBuy() const { ui().play(!ui().sounds.buy.empty() ? ui().sounds.buy : ui().sounds.ok); }
    void playUse() const { ui().play(!ui().sounds.use.empty() ? ui().sounds.use : ui().sounds.ok); }
    void playEquip() const { ui().play(!ui().sounds.equip.empty() ? ui().sounds.equip : ui().sounds.ok); }

    // --- общие окна ---
    // Окно справки: текст с переносом по словам (до lines строк).
    void drawHelp(const UiPainter& painter, const render::RectF& rect, const std::string& text, int lines = 2) const;
    // Текст с переносом по словам: строки шириной не больше widthPixels шрифтом sizeLogical лп.
    [[nodiscard]] std::vector<std::string> wrapText(const std::string& source, float widthPixels,
                                                    float sizeLogical) const;
    // Окно золота: «123 Жёлуди».
    void drawGold(const UiPainter& painter, const render::RectF& rect) const;
    // Портрет, имя, класс, уровень, HP и MP в прямоугольнике (пиксели). compact — без портрета.
    void drawActor(const UiPainter& painter, int actorId, const render::RectF& rect, bool compact = false) const;
    // Иконки состояний (номера в листе иконок) в ряд слева направо от (x, y) — пиксели; не больше max.
    void drawStateIcons(const UiPainter& painter, const std::vector<int>& icons, float x, float y, float sizeLogical,
                        int max = 4) const;
    // Иконки состояний персонажа по приоритету (без иконки — пропускаются).
    [[nodiscard]] std::vector<int> stateIcons(const gameplay::ActorState& actor) const;
    // Иконка и название в строке списка; enabled — обычным цветом, иначе приглушённо.
    void drawItemName(const UiPainter& painter, const ItemInfo& info, const render::RectF& rect, bool enabled) const;
    // Плотная подложка под окно поверх другой страницы (лп интерфейса): страница не просвечивает.
    void drawBacking(const UiPainter& painter, const render::RectF& rect) const;
    // Высота окна с rows строками по rowHeight (с отступами скина).
    [[nodiscard]] float windowHeight(int rows, float rowHeight = kRow) const;

protected:
    // Фон под окнами: по умолчанию затемнение карты под экраном. Титул рисует свой.
    virtual void drawBackground(render::Renderer& renderer, float opacity);

    // Страницы могут закрыть экран по «Меню».
    bool m_closeOnMenu = true;
    bool m_opaque = false;
    // Последнюю страницу «отмена» не закрывает (титул): кнопки «←» на ней нет.
    bool m_keepRoot = false;

private:
    ScreenEnv m_env;
    std::vector<std::unique_ptr<Page>> m_pages;
    std::vector<const Page*> m_removed; // убрать после шага (страница могла убрать саму себя)
    bool m_popped = false; // экран уже снят со стека сцен
    render::UiArea m_area; // область для окон (с кнопкой «←» — правее неё)
    render::UiArea m_fullArea; // вся область интерфейса
    float m_outputX = 0.0f;
    float m_outputY = 0.0f;
    bool m_drawn = false;
    std::uint64_t m_ticks = 0;
    int m_openness = 0; // 0…kOpenSteps
    bool m_closing = false;
};

// Общие страницы (save_screens.cpp).
// Слоты сохранений: save — сохранить (автосохранение только видно), иначе загрузить.
// closeAfterSave — после записи закрыть весь экран (команда "save-menu").
[[nodiscard]] std::unique_ptr<Page> makeSlotPage(bool save, bool closeAfterSave);
// Вопрос «Да / Нет» окном поверх страницы; onYes вызывается после закрытия окна.
[[nodiscard]] std::unique_ptr<Page> makeConfirmPage(std::string question, std::function<void(ScreenScene&)> onYes);
[[nodiscard]] std::unique_ptr<Page> makeSettingsPage();

} // namespace rccfrg::ui::detail
