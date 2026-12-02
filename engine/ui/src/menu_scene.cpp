// Главное меню и его страницы: предметы, навыки, снаряжение, статус, порядок партии.

#include "screen_base.hpp"

#include <rccfrg/core/log.hpp>
#include <rccfrg/core/random.hpp>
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

int clampIndex(int index, std::size_t size) {
    return size == 0 ? 0 : std::clamp(index, 0, static_cast<int>(size) - 1);
}

// Персонаж партии по позиции (0, если позиции нет).
int partyActor(const ScreenScene& screen, int position) {
    const std::vector<int>& party = screen.env().state.party();
    return position >= 0 && static_cast<std::size_t>(position) < party.size()
               ? party[static_cast<std::size_t>(position)]
               : 0;
}

// PageUp/PageDown (и стрелки ←/→ на страницах без колонок) — к другому персонажу.
int cyclePosition(const ScreenScene& screen, int position, int delta) {
    const auto size = static_cast<int>(screen.env().state.party().size());
    if (size == 0) {
        return 0;
    }
    return ((position + delta) % size + size) % size;
}

// --- предметы: выбор персонажа ---

class ItemTargetPage final : public Page {
public:
    explicit ItemTargetPage(int itemId, bool touch) : m_itemId(itemId) {
        m_actors.list().setTapToConfirm(true);
        if (touch) {
            m_actors.list().hideCursor(); // открыли пальцем — персонажа выбирают тапом
        }
    }

    [[nodiscard]] bool overlay() const override { return true; }

    void update(ScreenScene& screen) override {
        layout(screen);
        const ListResult result = m_actors.update(screen, true);
        if (result.event == ListEvent::Ok) {
            const int actorId = partyActor(screen, m_actors.index());
            std::vector<int> common;
            gameplay::Party party = screen.party();
            if (party.useItem(m_itemId, actorId, &common)) {
                screen.playUse();
                if (!common.empty() && screen.env().reservedCommonEvents != nullptr) {
                    auto& reserved = *screen.env().reservedCommonEvents;
                    reserved.insert(reserved.end(), common.begin(), common.end());
                    screen.close(); // общее событие идёт на карте
                    return;
                }
                if (screen.env().state.itemCount(data::ItemKind::Item, m_itemId) <= 0) {
                    screen.popPage();
                }
            } else {
                screen.playError();
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        screen.drawBacking(painter, m_actors.rect());
        const data::ItemDef* item = screen.db().item(m_itemId);
        const gameplay::Party party = screen.party();
        m_actors.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const int actorId = partyActor(screen, index);
            // Тому, кому предмет ничего не даст (HP и MP полные), — тускло.
            const bool useful = item != nullptr && party.hasEffect(*item, actorId);
            const UiPainter dim(painter.renderer(), screen.ui(), painter.area(),
                                painter.opacity() * (useful ? 1.0f : 0.45f));
            screen.drawActor(dim, actorId, rect, true);
        });
    }

private:
    void layout(const ScreenScene& screen) {
        const float width = std::min(480.0f, screen.width() - kMargin * 2.0f);
        const float top = kMargin + screen.windowHeight(2, 30.0f) + kGap;
        m_actors.layout(screen, {screen.width() - kMargin - width, top, width, screen.height() - top - kMargin},
                        static_cast<int>(screen.env().state.party().size()), 112.0f);
    }

    int m_itemId;
    ListWindow m_actors;
};

// --- предметы ---

class ItemPage final : public Page {
public:
    ItemPage() { m_items.list().setTapToConfirm(true); }

    void update(ScreenScene& screen) override {
        rebuild(screen);
        layout(screen);
        if (!m_inList) {
            const int before = m_category.index();
            const ListResult result = m_category.update(screen, true);
            if (m_category.index() != before) {
                rebuild(screen);
                m_items.setIndex(0);
                m_items.list().setTopRow(0);
            }
            if (result.event == ListEvent::Ok) {
                rebuild(screen);
                if (m_entries.empty()) {
                    screen.playError();
                } else {
                    screen.playOk();
                    m_inList = true;
                }
            } else if (result.event == ListEvent::Cancel) {
                screen.playCancel();
                screen.popPage();
            }
            return;
        }
        // Тап по категории в списке — сменить категорию. Жест принадлежит полосе от нажатия до
        // отпускания: Ok список отдаёт на отпускании, а настоящее касание длится несколько шагов
        // (раньше полоса видела только шаг нажатия, и сменить категорию пальцем было нельзя).
        if (screen.tapped(m_category.rect())) {
            m_categoryTouch = true;
        }
        if (m_categoryTouch) {
            const input::PointerState& pointer = screen.input().pointer();
            m_categoryTouch = pointer.pressed && !pointer.released;
            const ListResult result = m_category.update(screen, true);
            if (result.event == ListEvent::Ok) {
                rebuild(screen);
                m_items.setIndex(0);
                m_items.list().setTopRow(0);
                screen.playCursor();
            }
            return;
        }
        const ListResult result = m_items.update(screen, true);
        if (result.event == ListEvent::Ok && m_items.index() >= 0) {
            use(screen, m_entries[static_cast<std::size_t>(m_items.index())], result.touch);
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            m_inList = false;
        }
    }

    void resume(ScreenScene& screen) override {
        rebuild(screen);
        if (m_entries.empty()) {
            m_inList = false;
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        rebuild(screen);
        layout(screen);
        std::string help;
        if (m_inList && m_items.index() >= 0 && static_cast<std::size_t>(m_items.index()) < m_entries.size()) {
            const Entry& entry = m_entries[static_cast<std::size_t>(m_items.index())];
            help = screen.itemHelp({entry.kind, entry.id});
        }
        screen.drawHelp(painter, m_help, help);

        const Color text = screen.ui().color("text", colors::kText);
        m_category.draw(painter, screen, !m_inList, [&](int index, const RectF& rect) {
            // Вкладки по видам вещей (решение 4 плана M5d).
            const std::string name = index == 0   ? screen.term("menu.category.items", "Предметы")
                                     : index == 1 ? screen.term("menu.category.weapons", "Оружие")
                                     : index == 2 ? screen.term("menu.category.armors", "Экипировка")
                                                  : screen.term("menu.category.accessories", "Аксессуары");
            painter.textIn(name, rect, kFont, text, render::TextAlign::Center);
        });
        m_items.draw(
            painter, screen, m_inList,
            [&](int index, const RectF& rect) {
                const Entry& entry = m_entries[static_cast<std::size_t>(index)];
                screen.drawItemName(painter, screen.item(entry.kind, entry.id), rect, entry.enabled);
                const float inset = painter.px(10.0f);
                painter.textIn("×" + std::to_string(entry.count), {rect.x, rect.y, rect.width - inset, rect.height},
                               kSmallFont, entry.enabled ? text : colors::kDisabled, render::TextAlign::Right);
            },
            m_inList);
    }

private:
    struct Entry {
        data::ItemKind kind = data::ItemKind::Item;
        int id = 0;
        int count = 0;
        bool enabled = false;
    };

    void rebuild(const ScreenScene& screen) {
        std::vector<Entry> entries;
        const gameplay::GameState& state = screen.env().state;
        if (m_category.index() <= 0) {
            for (const auto& [id, count] : state.items()) {
                const data::ItemDef* def = screen.db().item(id);
                const bool enabled = def != nullptr && gameplay::Party::usableInMenu(*def);
                entries.push_back({data::ItemKind::Item, id, count, enabled});
            }
        } else {
            const auto kind = static_cast<data::ItemKind>(std::clamp(m_category.index(), 1, 3));
            for (const auto& [id, count] : state.items(kind)) {
                entries.push_back({kind, id, count, false});
            }
        }
        // Последняя штука вещи кончилась — следующие сдвинулись: один тап по строке не должен
        // применить вещь, которую в ней не выделяли.
        if (!sameItems(entries, m_entries)) {
            m_items.list().forgetTapSelection();
        }
        m_entries = std::move(entries);
    }

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_help = {kMargin, kMargin, width, screen.windowHeight(2, 30.0f)};
        const float categoryTop = m_help.y + m_help.height + kGap;
        const int category = std::max(0, m_category.index());
        m_category.layout(screen, {kMargin, categoryTop, width, screen.windowHeight(1)}, 4, kRow, 4);
        m_category.restoreIndex(category);
        const float listTop = categoryTop + screen.windowHeight(1) + kGap;
        const int columns = screen.width() >= 900.0f ? 2 : 1;
        m_items.layout(screen, {kMargin, listTop, width, screen.height() - listTop - kMargin},
                       static_cast<int>(m_entries.size()), kRow, columns);
    }

    void use(ScreenScene& screen, const Entry& entry, bool touch) {
        if (entry.kind != data::ItemKind::Item || !entry.enabled) {
            screen.playError();
            return;
        }
        const data::ItemDef* def = screen.db().item(entry.id);
        gameplay::Party party = screen.party();
        if (def->scope == data::ItemScope::DeadActor && !party.hasEffect(*def, data::kWholeParty)) {
            screen.playError(); // поднимать некого
            return;
        }
        if (def->scope == data::ItemScope::Actor || def->scope == data::ItemScope::DeadActor) {
            if (screen.env().state.party().empty()) {
                screen.playError();
                return;
            }
            screen.playOk();
            screen.pushPage(std::make_unique<ItemTargetPage>(entry.id, touch));
            return;
        }
        std::vector<int> common;
        if (!party.useItem(entry.id, data::kWholeParty, &common)) {
            screen.playError();
            return;
        }
        screen.playUse();
        if (!common.empty() && screen.env().reservedCommonEvents != nullptr) {
            auto& reserved = *screen.env().reservedCommonEvents;
            reserved.insert(reserved.end(), common.begin(), common.end());
            screen.close();
        }
    }

    RectF m_help;
    ListWindow m_category;
    ListWindow m_items;
    std::vector<Entry> m_entries;
    bool m_inList = false;
    bool m_categoryTouch = false; // касание началось на полосе категорий, пока открыт список
};

// --- навыки ---

// Разброс лечения в меню — от игрового времени (повторяемо в проверках по шагам).
core::Random menuRandom(const ScreenScene& screen) {
    return core::Random(static_cast<std::uint32_t>(screen.env().state.playFrames() * 2654435761u) ^ 0x5eedu);
}

// Применить навык; true — получилось (общие события эффектов — карте, меню закрывается).
bool useSkillFromMenu(ScreenScene& screen, int userId, int skillId, int targetId) {
    gameplay::Party party = screen.party();
    core::Random random = menuRandom(screen);
    std::vector<int> common;
    if (!party.useSkill(userId, skillId, targetId, screen.env().formulas, random, &common)) {
        screen.playError();
        return false;
    }
    screen.playUse();
    if (!common.empty() && screen.env().reservedCommonEvents != nullptr) {
        auto& reserved = *screen.env().reservedCommonEvents;
        reserved.insert(reserved.end(), common.begin(), common.end());
        screen.close(); // общее событие идёт на карте
    }
    return true;
}

// Навык на одного союзника — выбор цели (как у предметов).
class SkillTargetPage final : public Page {
public:
    SkillTargetPage(int userId, int skillId, bool touch) : m_userId(userId), m_skillId(skillId) {
        m_actors.list().setTapToConfirm(true);
        if (touch) {
            m_actors.list().hideCursor();
        }
    }

    [[nodiscard]] bool overlay() const override { return true; }

    void update(ScreenScene& screen) override {
        layout(screen);
        const ListResult result = m_actors.update(screen, true);
        if (result.event == ListEvent::Ok) {
            if (useSkillFromMenu(screen, m_userId, m_skillId, partyActor(screen, m_actors.index())) &&
                !screen.party().canUseSkill(m_userId, m_skillId)) {
                screen.popPage(); // MP кончились
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        screen.drawBacking(painter, m_actors.rect());
        const data::SkillDef* skill = screen.db().skill(m_skillId);
        const gameplay::Party party = screen.party();
        m_actors.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const int actorId = partyActor(screen, index);
            // Тому, кому навык ничего не даст, — тускло.
            const bool useful = skill != nullptr && party.skillHasEffect(m_userId, *skill, actorId);
            const UiPainter dim(painter.renderer(), screen.ui(), painter.area(),
                                painter.opacity() * (useful ? 1.0f : 0.45f));
            screen.drawActor(dim, actorId, rect, true);
        });
    }

private:
    void layout(const ScreenScene& screen) {
        const float width = std::min(480.0f, screen.width() - kMargin * 2.0f);
        const float top = kMargin + screen.windowHeight(2, 30.0f) + kGap;
        m_actors.layout(screen, {screen.width() - kMargin - width, top, width, screen.height() - top - kMargin},
                        static_cast<int>(screen.env().state.party().size()), 112.0f);
    }

    int m_userId;
    int m_skillId;
    ListWindow m_actors;
};

// Навыки персонажа: справка, кто (тап по стрелкам или PageUp/PageDown — другой персонаж), список
// с ценой MP. Навыки «только в бою» и те, на которые не хватает MP, — серые.
class SkillPage final : public Page {
public:
    explicit SkillPage(int position) : m_position(position) { m_skills.list().setTapToConfirm(true); }

    void update(ScreenScene& screen) override {
        const int actorId = partyActor(screen, m_position);
        if (actorId == 0) {
            screen.popPage();
            return;
        }
        rebuild(screen);
        layout(screen);
        if (actorId != m_logged) {
            m_logged = actorId;
            RCCFRG_LOG_INFO("ui", "Навыки: %s", screen.actorName(actorId).c_str());
        }
        // Другой персонаж: стрелки в окне персонажа или PageUp/PageDown.
        const bool several = screen.env().state.party().size() > 1;
        const bool previous = several && screen.tapped(arrowRect(false));
        const bool next = several && screen.tapped(arrowRect(true));
        if (previous || next) {
            switchActor(screen, next ? 1 : -1);
            return;
        }
        const ListResult result = m_skills.update(screen, true);
        if (result.event == ListEvent::PageDown || result.event == ListEvent::PageUp) {
            if (several) {
                switchActor(screen, result.event == ListEvent::PageDown ? 1 : -1);
            }
        } else if (result.event == ListEvent::Ok && m_skills.index() >= 0 &&
                   static_cast<std::size_t>(m_skills.index()) < m_ids.size()) {
            use(screen, actorId, m_ids[static_cast<std::size_t>(m_skills.index())], result.touch);
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        rebuild(screen);
        layout(screen);
        const int actorId = partyActor(screen, m_position);
        const gameplay::Party party = screen.party();
        std::string help;
        if (m_skills.index() >= 0 && static_cast<std::size_t>(m_skills.index()) < m_ids.size()) {
            if (const data::SkillDef* skill = screen.db().skill(m_ids[static_cast<std::size_t>(m_skills.index())])) {
                help = screen.text(skill->description);
            }
        }
        screen.drawHelp(painter, m_help, help);

        // Персонаж; по бокам — стрелки к другим.
        screen.drawBacking(painter, m_actor);
        const RectF actorRect = painter.toPixels(m_actor);
        painter.frame(actorRect);
        const float arrow = kArrowWidth;
        const bool several = screen.env().state.party().size() > 1;
        const RectF inner{m_actor.x + (several ? arrow : 12.0f), m_actor.y + 4.0f,
                          m_actor.width - (several ? arrow * 2.0f : 24.0f), m_actor.height - 8.0f};
        screen.drawActor(painter, actorId, painter.toPixels(inner), true);
        if (several) {
            const Color accent = screen.ui().color("accent", colors::kAccent);
            painter.textIn("←", painter.toPixels(arrowRect(false)), kFont, accent, render::TextAlign::Center);
            painter.textIn("→", painter.toPixels(arrowRect(true)), kFont, accent, render::TextAlign::Center);
        }

        const Color text = screen.ui().color("text", colors::kText);
        if (m_ids.empty()) {
            const RectF list = painter.toPixels(m_skills.rect());
            painter.frame(list);
            painter.textIn(screen.term("menu.noSkills", "Навыков пока нет."), list, kFont, colors::kDisabled,
                           render::TextAlign::Center);
            return;
        }
        m_skills.draw(painter, screen, true, [&](int index, const RectF& rect) {
            const data::SkillDef* skill = screen.db().skill(m_ids[static_cast<std::size_t>(index)]);
            if (skill == nullptr) {
                return;
            }
            const bool enabled = party.canUseSkill(actorId, skill->id);
            screen.drawItemName(painter, {screen.text(skill->name), {}, skill->icon, 0, true}, rect, enabled);
            if (skill->mpCost > 0) {
                painter.textIn(std::to_string(skill->mpCost) + " MP",
                               {rect.x, rect.y, rect.width - painter.px(10.0f), rect.height}, kSmallFont,
                               enabled ? text : colors::kDisabled, render::TextAlign::Right);
            }
        });
    }

private:
    static constexpr float kArrowWidth = 56.0f;

    void rebuild(const ScreenScene& screen) {
        const gameplay::ActorState* actor = screen.env().state.actor(partyActor(screen, m_position));
        m_ids = actor != nullptr ? actor->skills : std::vector<int>{};
    }

    void switchActor(ScreenScene& screen, int delta) {
        const int next = cyclePosition(screen, m_position, delta);
        if (next == m_position) {
            return;
        }
        m_position = next;
        m_skills.setIndex(0);
        m_skills.list().setTopRow(0);
        screen.playCursor();
    }

    void use(ScreenScene& screen, int actorId, int skillId, bool touch) {
        const data::SkillDef* skill = screen.db().skill(skillId);
        if (skill == nullptr || !screen.party().canUseSkill(actorId, skillId) ||
            (skill->scope == data::SkillScope::DeadAlly &&
             !screen.party().skillHasEffect(actorId, *skill, data::kWholeParty))) {
            screen.playError(); // нельзя или поднимать некого
            return;
        }
        if (skill->scope == data::SkillScope::Ally || skill->scope == data::SkillScope::DeadAlly) {
            screen.playOk();
            screen.pushPage(std::make_unique<SkillTargetPage>(actorId, skillId, touch));
            return;
        }
        (void)useSkillFromMenu(screen, actorId, skillId, data::kWholeParty);
    }

    [[nodiscard]] RectF arrowRect(bool next) const {
        return {next ? m_actor.x + m_actor.width - kArrowWidth : m_actor.x, m_actor.y, kArrowWidth, m_actor.height};
    }

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_help = {kMargin, kMargin, width, screen.windowHeight(2, 30.0f)};
        const float actorTop = m_help.y + m_help.height + kGap;
        const float actorWidth = std::min(width, 560.0f);
        m_actor = {kMargin, actorTop, actorWidth, 120.0f};
        const float listTop = actorTop + m_actor.height + kGap;
        const int columns = screen.width() >= 900.0f ? 2 : 1;
        const int index = m_skills.index();
        m_skills.layout(screen, {kMargin, listTop, width, screen.height() - listTop - kMargin},
                        static_cast<int>(m_ids.size()), kRow, columns);
        m_skills.restoreIndex(index);
    }

    int m_position;
    int m_logged = 0;
    RectF m_help;
    RectF m_actor;
    ListWindow m_skills;
    std::vector<int> m_ids;
};

// --- снаряжение ---

class EquipPage final : public Page {
public:
    explicit EquipPage(int position) : m_position(position) {
        m_items.list().setTapToConfirm(true); // первый тап — сравнение параметров, второй — надеть
    }

    void update(ScreenScene& screen) override {
        layout(screen);
        const int actorId = partyActor(screen, m_position);
        if (actorId == 0) {
            screen.popPage();
            return;
        }
        if (!m_inItems) {
            const ListResult result = m_slots.update(screen, true);
            if (result.event == ListEvent::PageDown || result.event == ListEvent::PageUp ||
                (screen.input().isRepeated(input::Action::Right) && !result.moved) ||
                (screen.input().isRepeated(input::Action::Left) && !result.moved)) {
                const bool forward =
                    result.event == ListEvent::PageDown ||
                    (result.event == ListEvent::None && screen.input().isRepeated(input::Action::Right));
                const int next = cyclePosition(screen, m_position, forward ? 1 : -1);
                if (next != m_position) {
                    m_position = next;
                    screen.playCursor();
                }
            } else if (result.event == ListEvent::Ok && m_slots.index() >= 0) {
                screen.playOk();
                m_inItems = true;
                buildCandidates(screen);
                m_items.setIndex(0);
                m_items.list().setTopRow(0);
            } else if (result.event == ListEvent::Cancel) {
                screen.playCancel();
                screen.popPage();
            }
            return;
        }
        buildCandidates(screen);
        layout(screen);
        const ListResult result = m_items.update(screen, true);
        if (result.event == ListEvent::Ok && m_items.index() >= 0) {
            gameplay::Party party = screen.party();
            const int equipmentId = m_candidates[static_cast<std::size_t>(m_items.index())];
            if (party.equip(actorId, slotId(screen), equipmentId)) {
                screen.playEquip();
                m_inItems = false;
            } else {
                screen.playError();
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            m_inItems = false;
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        const int actorId = partyActor(screen, m_position);
        const gameplay::ActorState* actor = screen.env().state.actor(actorId);
        if (actor == nullptr) {
            return;
        }
        const gameplay::Party party = screen.party();
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);

        // Справка: описание выбранной вещи (в слоте или в списке).
        const data::ItemKind kind = screen.db().system.slotKind(slotId(screen));
        int shownId = 0;
        if (m_inItems && m_items.index() >= 0 && static_cast<std::size_t>(m_items.index()) < m_candidates.size()) {
            shownId = m_candidates[static_cast<std::size_t>(m_items.index())];
        } else if (!m_inItems) {
            const auto it = actor->equipment.find(slotId(screen));
            shownId = it != actor->equipment.end() ? it->second.id : 0;
        }
        screen.drawHelp(painter, m_help, shownId != 0 ? screen.itemHelp({kind, shownId}, actor) : "");

        // Параметры: сейчас и с выбранной вещью.
        const RectF params = painter.toPixels(m_params);
        painter.frame(params);
        const float padX = painter.px(screen.ui().paddingX());
        const float padY = painter.px(screen.ui().paddingY());
        const float row = std::floor((params.height - padY * 2.0f) / 9.0f);
        RectF line{params.x + padX, params.y + padY, params.width - padX * 2.0f, row};
        painter.textIn(screen.actorName(actorId), line, kFont, accent);
        if (m_inItems) {
            // Выбирается вещь: какой слот.
            const auto& slots = screen.db().system.equipSlots;
            const int slot = clampIndex(m_slots.index(), slots.size());
            if (!slots.empty()) {
                painter.textIn(screen.text(slots[static_cast<std::size_t>(slot)].name), line, kSmallFont, muted,
                               render::TextAlign::Right);
            }
        } else if (screen.env().state.party().size() > 1) {
            painter.textIn("← →", line, kSmallFont, muted, render::TextAlign::Right);
        }
        const data::ParamArray now = party.params(*actor);
        const data::ParamArray after =
            m_inItems && m_items.index() >= 0 && static_cast<std::size_t>(m_items.index()) < m_candidates.size()
                ? party.paramsWith(*actor, slotId(screen), m_candidates[static_cast<std::size_t>(m_items.index())])
                : now;
        const float valueWidth = painter.px(56.0f);
        for (std::size_t i = 0; i < data::kParamCount; ++i) {
            line.y += row;
            painter.textIn(screen.paramName(static_cast<data::Param>(i)), line, kSmallFont, muted);
            const RectF current{line.x + line.width - valueWidth * 2.5f, line.y, valueWidth, line.height};
            painter.textIn(std::to_string(now[i]), current, kSmallFont, text, render::TextAlign::Right);
            if (m_inItems) {
                const Color color = after[i] > now[i] ? colors::kUp : after[i] < now[i] ? colors::kDown : text;
                painter.textIn("→", {current.x + valueWidth, line.y, valueWidth * 0.5f, line.height}, kSmallFont, muted,
                               render::TextAlign::Center);
                painter.textIn(std::to_string(after[i]),
                               {line.x + line.width - valueWidth, line.y, valueWidth, line.height}, kSmallFont, color,
                               render::TextAlign::Right);
            }
        }

        if (!m_inItems) {
            const auto& slots = screen.db().system.equipSlots;
            m_slots.draw(painter, screen, true, [&](int index, const RectF& rect) {
                const data::EquipSlotDef& slot = slots[static_cast<std::size_t>(index)];
                const float inset = painter.px(8.0f);
                const float nameWidth = std::round(rect.width * 0.34f);
                painter.textIn(screen.text(slot.name), {rect.x + inset, rect.y, nameWidth, rect.height}, kSmallFont,
                               muted);
                const auto it = actor->equipment.find(slot.id);
                const RectF item{rect.x + nameWidth, rect.y, rect.width - nameWidth, rect.height};
                if (it != actor->equipment.end()) {
                    screen.drawItemName(painter, screen.item(it->second.kind, it->second.id), item, true);
                } else {
                    painter.textIn("—", {item.x + inset, item.y, item.width, item.height}, kFont, colors::kDisabled);
                }
            });
        } else {
            m_items.draw(painter, screen, true, [&](int index, const RectF& rect) {
                const int id = m_candidates[static_cast<std::size_t>(index)];
                if (id == 0) {
                    painter.textIn(screen.term("menu.unequip", "— снять —"),
                                   {rect.x + painter.px(8.0f), rect.y, rect.width, rect.height}, kFont, muted);
                    return;
                }
                screen.drawItemName(painter, screen.item(kind, id), rect, true);
                const int count = screen.env().state.itemCount(kind, id);
                painter.textIn("×" + std::to_string(count),
                               {rect.x, rect.y, rect.width - painter.px(10.0f), rect.height}, kSmallFont, text,
                               render::TextAlign::Right);
            });
        }
    }

private:
    [[nodiscard]] std::string slotId(const ScreenScene& screen) const {
        const auto& slots = screen.db().system.equipSlots;
        const int index = clampIndex(m_slots.index(), slots.size());
        return slots.empty() ? std::string() : slots[static_cast<std::size_t>(index)].id;
    }

    // «Снять» и подходящие вещи из инвентаря для выбранного слота.
    void buildCandidates(const ScreenScene& screen) {
        m_candidates.assign(1, 0);
        const gameplay::ActorState* actor = screen.env().state.actor(partyActor(screen, m_position));
        if (actor == nullptr) {
            return;
        }
        const gameplay::Party party = screen.party();
        const std::string slot = slotId(screen);
        const data::ItemKind kind = screen.db().system.slotKind(slot);
        for (const auto& [id, count] : screen.env().state.items(kind)) {
            const data::EquipmentDef* def = screen.db().equipmentDef(kind, id);
            if (def != nullptr && def->slot == slot && party.canEquip(*actor, *def)) {
                m_candidates.push_back(id);
            }
        }
    }

    void layout(const ScreenScene& screen) {
        const float width = screen.width() - kMargin * 2.0f;
        m_help = {kMargin, kMargin, width, screen.windowHeight(2, 30.0f)};
        const float top = m_help.y + m_help.height + kGap;
        const float height = screen.height() - top - kMargin;
        const float left = std::min(400.0f, std::round((width - kGap) * 0.44f));
        m_params = {kMargin, top, left, height};
        const RectF right{kMargin + left + kGap, top, width - left - kGap, height};
        const int slot = m_slots.index();
        m_slots.layout(screen, right, static_cast<int>(screen.db().system.equipSlots.size()), kRow);
        if (slot >= 0) {
            m_slots.restoreIndex(slot);
        }
        const int item = m_items.index();
        m_items.layout(screen, right, static_cast<int>(m_candidates.size()), kRow);
        if (item >= 0) {
            m_items.restoreIndex(item);
        }
    }

    int m_position;
    RectF m_help;
    RectF m_params;
    ListWindow m_slots;
    ListWindow m_items;
    std::vector<int> m_candidates{0};
    bool m_inItems = false;
};

// --- статус ---

class StatusPage final : public Page {
public:
    explicit StatusPage(int position) : m_position(position) {}

    void update(ScreenScene& screen) override {
        const input::Input& in = screen.input();
        if (partyActor(screen, m_position) == 0) {
            screen.popPage();
            return;
        }
        if (in.isTriggered(input::Action::PageDown) || in.isRepeated(input::Action::Right) ||
            in.isRepeated(input::Action::Down)) {
            change(screen, 1);
        } else if (in.isTriggered(input::Action::PageUp) || in.isRepeated(input::Action::Left) ||
                   in.isRepeated(input::Action::Up)) {
            change(screen, -1);
        } else if (in.isTriggered(input::Action::Cancel) || in.isTriggered(input::Action::Ok) ||
                   in.pointer().released) {
            screen.playCancel();
            screen.popPage();
        }
    }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        const int actorId = partyActor(screen, m_position);
        const data::ActorDef* def = screen.db().actor(actorId);
        const gameplay::ActorState* actor = screen.env().state.actor(actorId);
        if (def == nullptr || actor == nullptr) {
            return;
        }
        const gameplay::Party party = screen.party();
        const Color text = screen.ui().color("text", colors::kText);
        const Color muted = screen.ui().color("muted", colors::kMuted);
        const Color accent = screen.ui().color("accent", colors::kAccent);

        const RectF frame =
            painter.toPixels({kMargin, kMargin, screen.width() - kMargin * 2.0f, screen.height() - kMargin * 2.0f});
        painter.frame(frame);
        const float padX = painter.px(screen.ui().paddingX());
        const float padY = painter.px(screen.ui().paddingY());
        const RectF inner{frame.x + padX, frame.y + padY, frame.width - padX * 2.0f, frame.height - padY * 2.0f};
        const float column = std::round((inner.width - painter.px(24.0f)) / 2.0f);

        // Слева: персонаж, уровень, опыт.
        const RectF summary{inner.x, inner.y, column, painter.px(136.0f)};
        screen.drawActor(painter, actorId, summary);
        const float row = painter.px(36.0f);
        RectF line{inner.x, summary.y + summary.height + painter.px(12.0f), column, row};
        const auto pair = [&](const std::string& label, const std::string& value) {
            painter.textIn(label, line, kSmallFont, muted);
            painter.textIn(value, line, kSmallFont, text, render::TextAlign::Right);
            line.y += row;
        };
        pair(screen.term("menu.exp", "Опыт"), std::to_string(actor->exp));
        const int next = party.expToNext(*actor);
        pair(screen.term("menu.next", "До следующего уровня"), next > 0 ? std::to_string(next) : "—");
        line.y += painter.px(8.0f);
        painter.textIn(screen.term("menu.equipment", "Снаряжение"), line, kSmallFont, accent);
        line.y += row;
        for (const data::EquipSlotDef& slot : screen.db().system.equipSlots) {
            if (line.y + row > inner.y + inner.height) {
                break;
            }
            const auto it = actor->equipment.find(slot.id);
            painter.textIn(screen.text(slot.name), line, kSmallFont, muted);
            const std::string name =
                it != actor->equipment.end() ? screen.item(it->second.kind, it->second.id).name : "—";
            painter.textIn(name, line, kSmallFont, text, render::TextAlign::Right);
            line.y += row;
        }
        // Наборы (решение 4 плана M5d): надетые вещи наборов; полный набор даёт бонус — выделен.
        const std::vector<gameplay::Party::SetProgress> sets = party.sets(*actor);
        if (!sets.empty() && line.y + row * 2.0f <= inner.y + inner.height) {
            line.y += painter.px(8.0f);
            painter.textIn(screen.term("menu.sets", "Наборы"), line, kSmallFont, accent);
            line.y += row;
            for (const gameplay::Party::SetProgress& progress : sets) {
                if (line.y + row > inner.y + inner.height) {
                    break;
                }
                painter.textIn(screen.text(progress.set->name), line, kSmallFont,
                               progress.complete() ? colors::kUp : muted);
                painter.textIn(std::to_string(progress.worn) + "/" + std::to_string(progress.total), line, kSmallFont,
                               progress.complete() ? colors::kUp : text, render::TextAlign::Right);
                line.y += row;
            }
        }

        // Справа: параметры.
        const data::ParamArray values = party.params(*actor);
        RectF param{inner.x + column + painter.px(24.0f), inner.y, column, row};
        painter.textIn(screen.term("menu.params", "Параметры"), param, kSmallFont, accent);
        if (screen.env().state.party().size() > 1) {
            painter.textIn("← →", param, kSmallFont, muted, render::TextAlign::Right);
        }
        param.y += row;
        for (std::size_t i = 0; i < data::kParamCount; ++i) {
            painter.textIn(screen.paramName(static_cast<data::Param>(i)), param, kSmallFont, muted);
            painter.textIn(std::to_string(values[i]), param, kSmallFont, text, render::TextAlign::Right);
            param.y += row;
        }
    }

private:
    void change(ScreenScene& screen, int delta) {
        const int next = cyclePosition(screen, m_position, delta);
        if (next != m_position) {
            m_position = next;
            screen.playCursor();
        }
    }

    int m_position;
};

// --- главное меню ---

enum class Command { Items, Skills, Equip, Status, Formation, Save, Options, ToTitle };

class MainPage final : public Page {
public:
    void update(ScreenScene& screen) override {
        layout(screen);
        if (!m_inParty) {
            // Тап по партии сразу выбирает персонажа для последней команды, где он нужен.
            const ListResult result = m_commands.update(screen, true);
            if (result.event == ListEvent::Ok) {
                choose(screen, m_list[static_cast<std::size_t>(m_commands.index())], result.touch);
            } else if (result.event == ListEvent::Cancel) {
                screen.playCancel();
                screen.close();
            }
            return;
        }
        const ListResult result = m_party.update(screen, true);
        if (result.event == ListEvent::Ok && m_party.index() >= 0) {
            const int position = m_party.index();
            switch (m_pending) {
            case Command::Skills:
                screen.playOk();
                screen.pushPage(std::make_unique<SkillPage>(position));
                break;
            case Command::Equip:
                screen.playOk();
                screen.pushPage(std::make_unique<EquipPage>(position));
                break;
            case Command::Status:
                screen.playOk();
                screen.pushPage(std::make_unique<StatusPage>(position));
                break;
            case Command::Formation:
                if (m_formationFirst < 0) {
                    m_formationFirst = position; // первый — кого переставить
                    screen.playOk();
                } else if (m_formationFirst == position) {
                    m_formationFirst = -1; // повторный тап по отмеченному — передумал
                    screen.playCancel();
                } else {
                    gameplay::Party party = screen.party();
                    party.swap(static_cast<std::size_t>(m_formationFirst), static_cast<std::size_t>(position));
                    m_formationFirst = -1;
                    screen.playOk();
                }
                break;
            default:
                break;
            }
        } else if (result.event == ListEvent::Cancel) {
            screen.playCancel();
            if (m_formationFirst >= 0) {
                m_formationFirst = -1;
            } else {
                m_inParty = false;
            }
        }
    }

    void resume(ScreenScene& screen) override { layout(screen); }

    void draw(const UiPainter& painter, ScreenScene& screen) override {
        layout(screen);
        const Color text = screen.ui().color("text", colors::kText);
        m_commands.draw(painter, screen, !m_inParty, [&](int index, const RectF& rect) {
            const Command command = m_list[static_cast<std::size_t>(index)];
            const bool disabled = command == Command::Save && !screen.env().state.saveEnabled();
            painter.textIn(commandName(screen, command), {rect.x + painter.px(12.0f), rect.y, rect.width, rect.height},
                           kFont, disabled ? colors::kDisabled : text);
        });
        m_party.draw(
            painter, screen, m_inParty,
            [&](int index, const RectF& rect) {
                if (index == m_formationFirst) {
                    painter.fill(rect, withOpacity(screen.ui().color("accent", colors::kAccent), 0.22f));
                }
                screen.drawActor(painter, partyActor(screen, index), rect);
            },
            m_inParty);
        screen.drawGold(painter, m_gold);
    }

private:
    static std::string commandName(const ScreenScene& screen, Command command) {
        switch (command) {
        case Command::Items:
            return screen.term("menu.items", "Предметы");
        case Command::Skills:
            return screen.term("menu.skills", "Навыки");
        case Command::Equip:
            return screen.term("menu.equip", "Снаряжение");
        case Command::Status:
            return screen.term("menu.status", "Статус");
        case Command::Formation:
            return screen.term("menu.formation", "Порядок");
        case Command::Save:
            return screen.term("menu.save", "Сохранить");
        case Command::Options:
            return screen.term("menu.options", "Настройки");
        case Command::ToTitle:
            break;
        }
        return screen.term("menu.toTitle", "На титул");
    }

    void choose(ScreenScene& screen, Command command, bool touch) {
        switch (command) {
        case Command::Items:
            screen.playOk();
            screen.pushPage(std::make_unique<ItemPage>());
            return;
        case Command::Skills:
        case Command::Equip:
        case Command::Status:
        case Command::Formation:
            if (screen.env().state.party().empty() ||
                (command == Command::Formation && screen.env().state.party().size() < 2)) {
                screen.playError();
                return;
            }
            screen.playOk();
            m_pending = command;
            m_inParty = true;
            m_formationFirst = -1;
            if (m_party.index() < 0) {
                m_party.setIndex(0);
            }
            if (touch) {
                // Пальцем персонажа выбирают тапом: курсор на первом не должен выглядеть выбором.
                m_party.list().hideCursor();
            }
            return;
        case Command::Save:
            if (!screen.env().state.saveEnabled()) {
                screen.playError();
                return;
            }
            screen.playOk();
            screen.pushPage(makeSlotPage(true, false));
            return;
        case Command::Options:
            screen.playOk();
            screen.pushPage(makeSettingsPage());
            return;
        case Command::ToTitle:
            screen.playOk();
            screen.pushPage(makeConfirmPage(screen.term("menu.toTitleAsk", "Выйти на титул? Несохранённое пропадёт."),
                                            [](ScreenScene& s) {
                                                if (s.env().flow != nullptr) {
                                                    s.env().flow->toTitle();
                                                }
                                            }));
            return;
        }
    }

    // Команды меню: «Сохранить» — если проект разрешает сохраняться из меню; настройки и титул —
    // если плеер их поддерживает.
    void buildCommands(const ScreenScene& screen) {
        m_list = {Command::Items, Command::Skills, Command::Equip, Command::Status, Command::Formation};
        if (screen.env().flow != nullptr) {
            if (screen.db().system.saveInMenu) {
                m_list.push_back(Command::Save);
            }
            m_list.push_back(Command::Options);
            m_list.push_back(Command::ToTitle);
        }
    }

    void layout(const ScreenScene& screen) {
        buildCommands(screen);
        const float width = std::min(250.0f, std::round(screen.width() * 0.26f));
        const int command = std::max(0, m_commands.index());
        const float goldHeight = screen.windowHeight(1, 44.0f);
        const auto count = static_cast<int>(m_list.size());
        const float height = std::min(screen.windowHeight(count), screen.height() - kMargin * 2.0f - goldHeight - kGap);
        m_commands.layout(screen, {kMargin, kMargin, width, height}, count);
        m_commands.restoreIndex(command); // setIndex вернул бы к курсору список, прокрученный свайпом
        m_gold = {kMargin, screen.height() - kMargin - goldHeight, width, goldHeight};
        const float left = kMargin + width + kGap;
        const RectF status{left, kMargin, screen.width() - left - kMargin, screen.height() - kMargin * 2.0f};
        const int position = m_party.index();
        const float rowHeight =
            std::clamp(std::floor((status.height - screen.ui().paddingY() * 2.0f) / 4.0f), 112.0f, 140.0f);
        m_party.layout(screen, status, static_cast<int>(screen.env().state.party().size()), rowHeight);
        if (position >= 0) {
            m_party.restoreIndex(position);
        }
    }

    std::vector<Command> m_list;
    ListWindow m_commands;
    ListWindow m_party;
    RectF m_gold;
    bool m_inParty = false;
    Command m_pending = Command::Status;
    int m_formationFirst = -1;
};

class MenuScene final : public ScreenScene {
public:
    explicit MenuScene(const ScreenEnv& env) : ScreenScene(env) { pushPage(std::make_unique<MainPage>()); }
};

} // namespace
} // namespace detail

std::unique_ptr<scene::Scene> createMenuScene(const ScreenEnv& env) {
    return std::make_unique<detail::MenuScene>(env);
}

} // namespace rccfrg::ui
