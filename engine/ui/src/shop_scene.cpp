// Магазин: покупка, продажа, выбор количества.

#include "screen_base.hpp"

#include <rccfrg/input/input.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace rccfrg::ui {

namespace detail {
namespace {

using render::Color;
using render::RectF;

// Строка списка магазина: товар или вещь из инвентаря.
struct ShopEntry {
    data::ItemKind kind = data::ItemKind::Item;
    int id = 0;
    int price = 0;
    int max = 0; // сколько можно купить или продать
};

// Окно количества поверх списка.
class QuantityPage final : public Page {
public:
    QuantityPage(ShopEntry entry, bool buying) : m_entry(entry), m_buying(buying) {}

    [[nodiscard]] bool overlay() const override { return true; }

    void update(ScreenScene& screen) override {
        layout(screen);
        const input::Input& in = screen.input();
        int delta = 0;
        if (in.isRepeated(input::Action::Right) || screen.tapped(m_plus)) {
            delta = 1;
        } else if (in.isRepeated(input::Action::Left) || screen.tapped(m_minus)) {
            delta = -1;
        } else if (in.isRepeated(input::Action::Up)) {
            delta = 10;
        } else if (in.isRepeated(input::Action::Down)) {
            delta = -10;
        }
        if (delta != 0) {
            const int next = std::clamp(m_count + delta, 1, std::max(1, m_entry.max));
            if (next != m_count) {
                m_count = next;
                screen.playCursor();
            }
            return;
        }
        if (in.isTriggered(input::Action::Ok) || screen.tapped(m_confirm)) {
            gameplay::Party party = screen.party();
            const bool done = m_buying ? party.buy(m_entry.kind, m_entry.id, m_count, m_entry.price)
                                       : party.sell(m_entry.kind, m_entry.id, m_count);
            if (done) {
                screen.playBuy();
                screen.popPage();
            } else {
                screen.playError();
            }
        } else if (in.isTriggered(input::Action::Cancel) || (in.pointer().triggered && !screen.tapped(m_window))) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);
        screen.drawBacking(painter, m_window);
        const RectF frame = painter.toPixels(m_window);
        painter.frame(frame);
        const float padX = painter.px(screen.ui().paddingX());
        const RectF nameRow = painter.toPixels(m_nameRow);
        screen.drawItemName(painter, screen.item(m_entry.kind, m_entry.id), nameRow, true);

        // − количество +
        const auto button = [&](const RectF& logical, std::string_view label) {
            const RectF rect = painter.toPixels(logical);
            painter.fill(rect, {0.12f, 0.14f, 0.22f, 0.9f});
            painter.cursor(rect, 0.0f, true);
            painter.textIn(label, rect, kTitleFont, accent, render::TextAlign::Center);
        };
        button(m_minus, "−");
        button(m_plus, "+");
        painter.textIn("× " + std::to_string(m_count), painter.toPixels(m_countBox), kTitleFont, text,
                       render::TextAlign::Center);

        const RectF totalRow = painter.toPixels(m_totalRow);
        painter.textIn(screen.term("shop.total", "Итого"),
                       {totalRow.x + padX / 2.0f, totalRow.y, totalRow.width, totalRow.height}, kSmallFont, muted);
        const std::string unit = screen.currency();
        const float unitWidth = painter.textWidth(unit, kFont);
        painter.textIn(unit, totalRow, kFont, accent, render::TextAlign::Right);
        painter.textIn(std::to_string(static_cast<long long>(m_entry.price) * m_count),
                       {totalRow.x, totalRow.y, totalRow.width - unitWidth - painter.px(10.0f), totalRow.height}, kFont,
                       text, render::TextAlign::Right);

        const RectF confirm = painter.toPixels(m_confirm);
        painter.cursor(confirm, screen.pulse());
        painter.textIn(m_buying ? screen.term("shop.buy", "Купить") : screen.term("shop.sell", "Продать"), confirm,
                       kFont, text, render::TextAlign::Center);
    }

private:
    void layout(const ScreenScene& screen) {
        const float width = std::min(520.0f, screen.width() - kMargin * 2.0f);
        const float padX = screen.ui().paddingX();
        const float padY = screen.ui().paddingY();
        const float row = 56.0f;
        const float height = row * 4.0f + padY * 2.0f;
        m_window = {std::round((screen.width() - width) / 2.0f), std::round((screen.height() - height) / 2.0f), width,
                    height};
        const float x = m_window.x + padX / 2.0f;
        const float inner = width - padX;
        float y = m_window.y + padY;
        m_nameRow = {x, y, inner, row};
        y += row;
        const float buttonWidth = 72.0f;
        m_minus = {x + padX / 2.0f, y + 4.0f, buttonWidth, row - 8.0f};
        m_plus = {x + inner - padX / 2.0f - buttonWidth, y + 4.0f, buttonWidth, row - 8.0f};
        m_countBox = {m_minus.x + buttonWidth, y, m_plus.x - m_minus.x - buttonWidth, row};
        y += row;
        m_totalRow = {x + padX / 2.0f, y, inner - padX, row};
        y += row;
        m_confirm = {x + inner * 0.25f, y + 4.0f, inner * 0.5f, row - 8.0f};
    }

    ShopEntry m_entry;
    bool m_buying;
    int m_count = 1;
    RectF m_window;
    RectF m_nameRow;
    RectF m_minus;
    RectF m_plus;
    RectF m_countBox;
    RectF m_totalRow;
    RectF m_confirm;
};

class ShopPage final : public Page {
public:
    explicit ShopPage(data::ShopCommand command) : m_command(std::move(command)) {
        m_list.list().setTapToConfirm(true); // первый тап — описание и кому подойдёт, второй — количество
    }

    void update(ScreenScene& screen) override {
        rebuild(screen);
        layout(screen);
        if (m_mode == Mode::Commands) {
            const ListResult result = m_commands.update(screen, true);
            if (result.event == ListEvent::Ok) {
                choose(screen, m_commands.index());
            } else if (result.event == ListEvent::Cancel) {
                screen.playCancel();
                screen.close();
            }
            return;
        }
        // Тап по командам из списка — сменить режим. Жест принадлежит командам от нажатия до
        // отпускания: Ok список отдаёт на отпускании, а настоящее касание длится несколько шагов.
        if (screen.tapped(m_commands.rect())) {
            m_commandsTouch = true;
        }
        if (m_commandsTouch) {
            const input::PointerState& pointer = screen.input().pointer();
            m_commandsTouch = pointer.pressed && !pointer.released;
            const ListResult result = m_commands.update(screen, true);
            if (result.event == ListEvent::Ok) {
                choose(screen, m_commands.index());
            }
            return;
        }
        const ListResult result = m_list.update(screen, true);
        if (result.event == ListEvent::Ok && m_list.index() >= 0) {
            const ShopEntry& entry = m_entries[static_cast<std::size_t>(m_list.index())];
            if (entry.max <= 0) {
                screen.playError();
            } else {
                screen.playOk();
                screen.pushPage(std::make_unique<QuantityPage>(entry, m_mode == Mode::Buy));
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            m_mode = Mode::Commands;
        }
    }

    void resume(ScreenScene& screen) override {
        rebuild(screen);
        if (m_mode == Mode::Sell && m_entries.empty()) {
            m_mode = Mode::Commands;
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        rebuild(screen);
        layout(screen);
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);

        const ShopEntry* selected = nullptr;
        if (m_mode != Mode::Commands && m_list.index() >= 0 &&
            static_cast<std::size_t>(m_list.index()) < m_entries.size()) {
            selected = &m_entries[static_cast<std::size_t>(m_list.index())];
        }
        screen.drawHelp(painter, m_help, selected != nullptr ? screen.itemHelp({selected->kind, selected->id}) : "");

        m_commands.draw(painter, screen, m_mode == Mode::Commands, [&](int index, const RectF& rect) {
            const bool disabled = index == 1 && m_command.purchaseOnly;
            painter.textIn(commandName(screen, index), rect, kFont, disabled ? colors::kDisabled : text,
                           render::TextAlign::Center);
        });
        screen.drawGold(painter, m_gold);

        m_list.draw(
            painter, screen, m_mode != Mode::Commands,
            [&](int index, const RectF& rect) {
                const ShopEntry& entry = m_entries[static_cast<std::size_t>(index)];
                const bool enabled = entry.max > 0;
                screen.drawItemName(painter, screen.item(entry.kind, entry.id), rect, enabled);
                painter.textIn(std::to_string(entry.price),
                               {rect.x, rect.y, rect.width - painter.px(10.0f), rect.height}, kFont,
                               enabled ? text : colors::kDisabled, render::TextAlign::Right);
            },
            m_mode != Mode::Commands);

        // Справа: сколько есть и кому подойдёт вещь.
        const RectF info = painter.toPixels(m_info);
        painter.frame(info);
        if (selected == nullptr) {
            return;
        }
        const float padX = painter.px(screen.ui().paddingX());
        const float padY = painter.px(screen.ui().paddingY());
        const float row = painter.px(34.0f);
        RectF line{info.x + padX, info.y + padY, info.width - padX * 2.0f, row};
        const gameplay::GameState& state = screen.env().state;
        painter.textIn(screen.term("shop.owned", "В наличии"), line, kSmallFont, muted);
        painter.textIn(std::to_string(state.itemCount(selected->kind, selected->id)), line, kSmallFont, text,
                       render::TextAlign::Right);
        line.y += row;
        if (!data::isEquipment(selected->kind)) {
            return;
        }
        if (const int equipped = state.equippedCount({selected->kind, selected->id}); equipped > 0) {
            painter.textIn(screen.term("shop.equipped", "Надето"), line, kSmallFont, muted);
            painter.textIn(std::to_string(equipped), line, kSmallFont, text, render::TextAlign::Right);
            line.y += row;
        }
        line.y += painter.px(6.0f);
        const data::EquipmentDef* def = screen.db().equipmentDef(selected->kind, selected->id);
        const gameplay::Party party = screen.party();
        for (const int actorId : state.party()) {
            const gameplay::ActorState* actor = state.actor(actorId);
            if (def == nullptr || actor == nullptr || line.y + row * 2.0f > info.y + info.height) {
                break;
            }
            painter.textIn(screen.actorName(actorId), line, kSmallFont, accent);
            line.y += row;
            if (!party.canEquip(*actor, *def)) {
                painter.textIn(screen.term("shop.cannotEquip", "не может надеть"), line, kSmallFont, colors::kDisabled);
                line.y += row;
                continue;
            }
            // Как изменятся параметры, если надеть вместо того, что сейчас в слоте.
            const data::ParamArray now = party.params(*actor);
            const data::ParamArray after = party.paramsWith(*actor, def->slot, def->id);
            std::string changes;
            float x = line.x;
            bool any = false;
            for (std::size_t i = 0; i < data::kParamCount; ++i) {
                const int diff = after[i] - now[i];
                if (diff == 0) {
                    continue;
                }
                any = true;
                changes =
                    screen.paramName(static_cast<data::Param>(i)) + (diff > 0 ? " +" : " ") + std::to_string(diff);
                const float width = painter.textWidth(changes, kSmallFont - 2.0f);
                if (x + width > line.x + line.width) {
                    line.y += row;
                    x = line.x;
                }
                painter.text(changes, x, line.y + painter.px(6.0f), kSmallFont - 2.0f,
                             diff > 0 ? colors::kUp : colors::kDown);
                x += width + painter.px(14.0f);
            }
            if (!any) {
                painter.textIn(screen.term("shop.noChange", "без изменений"), line, kSmallFont - 2.0f, muted);
            }
            line.y += row;
        }
    }

private:
    enum class Mode { Commands, Buy, Sell };

    static std::string commandName(const ScreenScene& screen, int index) {
        switch (index) {
        case 0:
            return screen.term("shop.buy", "Купить");
        case 1:
            return screen.term("shop.sell", "Продать");
        default:
            return screen.term("shop.leave", "Выйти");
        }
    }

    void choose(ScreenScene& screen, int index) {
        if (index == 0) {
            screen.playOk();
            m_mode = Mode::Buy;
        } else if (index == 1) {
            m_mode = Mode::Sell;
            rebuild(screen);
            if (m_command.purchaseOnly || m_entries.empty()) {
                m_mode = Mode::Commands;
                screen.playError();
                return;
            }
            screen.playOk();
        } else {
            screen.playCancel();
            screen.close();
            return;
        }
        rebuild(screen);
        m_list.setIndex(0);
        m_list.list().setTopRow(0);
    }

    void rebuild(const ScreenScene& screen) {
        std::vector<ShopEntry> entries = collect(screen);
        // Вещь продана вся — следующие сдвинулись: один тап по строке не должен открыть продажу вещи,
        // которую в ней не выделяли.
        if (!sameItems(entries, m_entries)) {
            m_list.list().forgetTapSelection();
        }
        m_entries = std::move(entries);
    }

    // Строки списка: товары (покупка) или вещи из инвентаря (продажа).
    [[nodiscard]] std::vector<ShopEntry> collect(const ScreenScene& screen) const {
        std::vector<ShopEntry> entries;
        const gameplay::Party party = screen.party();
        const gameplay::GameState& state = screen.env().state;
        if (m_mode != Mode::Sell) {
            for (const data::ShopGood& good : m_command.goods) {
                const int price = party.buyPrice(good);
                if (price >= 0) {
                    entries.push_back({good.kind, good.id, price, party.maxBuy(good.kind, good.id, price)});
                }
            }
            return entries;
        }
        for (const auto& [id, count] : state.items()) {
            const int price = party.sellPrice(data::ItemKind::Item, id);
            entries.push_back({data::ItemKind::Item, id, price, price > 0 ? count : 0});
        }
        for (const data::ItemKind kind : data::kEquipmentKinds) {
            for (const auto& [id, count] : state.items(kind)) {
                const int price = party.sellPrice(kind, id);
                entries.push_back({kind, id, price, price > 0 ? count : 0});
            }
        }
        return entries;
    }

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_help = {kMargin, kMargin, width, screen.windowHeight(2, 30.0f)};
        const float top = m_help.y + m_help.height + kGap;
        const float goldWidth = std::min(260.0f, std::round(width * 0.3f));
        const float rowHeight = screen.windowHeight(1);
        const int command = std::max(0, m_commands.index());
        m_commands.layout(screen, {kMargin, top, width - goldWidth - kGap, rowHeight}, 3, kRow, 3);
        m_commands.restoreIndex(command);
        m_gold = {kMargin + width - goldWidth, top, goldWidth, rowHeight};
        const float listTop = top + rowHeight + kGap;
        const float listWidth = std::round((width - kGap) * 0.56f);
        const int index = m_list.index();
        m_list.layout(screen, {kMargin, listTop, listWidth, screen.height() - listTop - kMargin},
                      static_cast<int>(m_entries.size()));
        if (index >= 0) {
            m_list.restoreIndex(index);
        }
        m_info = {kMargin + listWidth + kGap, listTop, width - listWidth - kGap, screen.height() - listTop - kMargin};
    }

    data::ShopCommand m_command;
    Mode m_mode = Mode::Commands;
    bool m_commandsTouch = false; // касание началось на командах, пока открыт список
    RectF m_help;
    RectF m_gold;
    RectF m_info;
    ListWindow m_commands;
    ListWindow m_list;
    std::vector<ShopEntry> m_entries;
};

class ShopScene final : public ScreenScene {
public:
    ShopScene(const ScreenEnv& env, data::ShopCommand command) : ScreenScene(env) {
        m_closeOnMenu = false;
        pushPage(std::make_unique<ShopPage>(std::move(command)));
    }
};

} // namespace
} // namespace detail

std::unique_ptr<scene::Scene> createShopScene(const ScreenEnv& env, data::ShopCommand command) {
    return std::make_unique<detail::ShopScene>(env, std::move(command));
}

} // namespace rccfrg::ui
