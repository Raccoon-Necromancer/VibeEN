#pragma once

#include <rccfrg/data/event.hpp>
#include <rccfrg/data/map.hpp>
#include <rccfrg/gameplay/game_state.hpp>
#include <rccfrg/gameplay/message.hpp>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::gameplay {

// Активная страница события: последняя, условия которой выполнены; -1 — ни одной.
[[nodiscard]] int activePage(const data::MapEventDef& event, const GameState& state, std::string_view mapId);

// Интерпретатор команд события — сопрограмма: стек кадров (список команд, индекс следующей).
// update() выполняет команды до первого ожидания (сообщение открыто, выбор не сделан,
// "wait" N шагов) и продолжает с того же места в следующем шаге. Ветви "choice" и "if" —
// новые кадры стека.
//
// Списки команд принадлежат карте (data::MapDef) и должны жить, пока событие идёт.
class EventInterpreter {
public:
    // Предохранитель от бесконечных циклов: сколько команд выполняется за шаг, не больше.
    static constexpr int kMaxCommandsPerStep = 10000;

    EventInterpreter(GameState& state, MessageModel& messages);

    // Начать список команд события eventId на карте mapId (для локальных переключателей).
    void start(const data::CommandList& commands, std::string mapId, int eventId);
    void stop();

    [[nodiscard]] bool running() const noexcept { return !m_stack.empty(); }
    [[nodiscard]] int eventId() const noexcept { return m_eventId; }

    void update();

private:
    struct Frame {
        const data::CommandList* list = nullptr;
        std::size_t index = 0;
    };

    // false — команда начала ожидание, выполнение шага закончено.
    bool execute(const data::EventCommand& command);
    void showText(const data::TextCommand& text);
    void showChoice(const data::ChoiceCommand& choice, const data::TextCommand* text);
    void pushBranch(const data::CommandList& list);

    GameState& m_state;
    MessageModel& m_messages;
    std::vector<Frame> m_stack;
    std::string m_mapId;
    int m_eventId = 0;

    bool m_waitMessage = false;
    const data::ChoiceCommand* m_pendingChoice = nullptr; // выбор, ответа на который ждём
    int m_waitFrames = 0;
};

} // namespace rccfrg::gameplay
