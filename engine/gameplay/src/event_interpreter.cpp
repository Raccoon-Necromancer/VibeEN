#include <rccfrg/gameplay/event_interpreter.hpp>

#include <rccfrg/core/log.hpp>

#include <type_traits>
#include <utility>
#include <variant>

namespace rccfrg::gameplay {

// ---------------------------------------------------------------------------------------------
// MessageModel

void MessageModel::open(MessageRequest request) {
    m_request = std::move(request);
    m_state = State::Open;
    m_answer = -1;
    ++m_serial;
}

std::optional<int> MessageModel::takeAnswer() {
    if (m_state != State::Answered) {
        return std::nullopt;
    }
    m_state = State::Idle;
    return m_answer;
}

void MessageModel::answer(int choice) {
    if (m_state != State::Open) {
        return;
    }
    m_answer = choice;
    m_state = State::Answered;
}

// ---------------------------------------------------------------------------------------------

int activePage(const data::MapEventDef& event, const GameState& state, std::string_view mapId) {
    for (std::size_t i = event.pages.size(); i-- > 0;) {
        if (state.check(event.pages[i].conditions, mapId, event.id)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

EventInterpreter::EventInterpreter(GameState& state, MessageModel& messages) : m_state(state), m_messages(messages) {}

void EventInterpreter::start(const data::CommandList& commands, std::string mapId, int eventId) {
    stop();
    m_mapId = std::move(mapId);
    m_eventId = eventId;
    m_stack.push_back({&commands, 0});
}

void EventInterpreter::stop() {
    m_stack.clear();
    m_waitMessage = false;
    m_pendingChoice = nullptr;
    m_waitFrames = 0;
}

void EventInterpreter::pushBranch(const data::CommandList& list) {
    if (!list.empty()) {
        m_stack.push_back({&list, 0});
    }
}

void EventInterpreter::update() {
    if (m_waitMessage) {
        const std::optional<int> answer = m_messages.takeAnswer();
        if (!answer) {
            return;
        }
        m_waitMessage = false;
        if (const data::ChoiceCommand* choice = std::exchange(m_pendingChoice, nullptr)) {
            const int index = *answer;
            if (index >= 0 && static_cast<std::size_t>(index) < choice->branches.size()) {
                pushBranch(choice->branches[static_cast<std::size_t>(index)]);
            } else {
                RCCFRG_LOG_WARN("event", "Событие %d: ответ %d вне вариантов выбора", m_eventId, index);
            }
        }
    }
    if (m_waitFrames > 0) {
        if (--m_waitFrames > 0) {
            return;
        }
    }

    for (int executed = 0; executed < kMaxCommandsPerStep; ++executed) {
        // Закончившиеся списки снимаются со стека: продолжается список, из которого пришли в ветвь.
        while (!m_stack.empty() && m_stack.back().index >= m_stack.back().list->size()) {
            m_stack.pop_back();
        }
        if (m_stack.empty()) {
            return;
        }
        Frame& frame = m_stack.back();
        const data::EventCommand& command = (*frame.list)[frame.index++];
        if (!execute(command)) {
            return;
        }
    }
    RCCFRG_LOG_WARN("event", "Событие %d выполнило %d команд за один шаг: продолжение в следующем", m_eventId,
                    kMaxCommandsPerStep);
}

void EventInterpreter::showText(const data::TextCommand& text) {
    // Если сразу за сообщением идёт выбор, они показываются вместе: вопрос остаётся на экране,
    // пока игрок выбирает ответ.
    Frame& frame = m_stack.back();
    if (frame.index < frame.list->size()) {
        if (const auto* choice = std::get_if<data::ChoiceCommand>(&(*frame.list)[frame.index].body)) {
            ++frame.index;
            showChoice(*choice, &text);
            return;
        }
    }
    m_messages.open({text.speaker, text.text, {}, -1});
    m_waitMessage = true;
}

void EventInterpreter::showChoice(const data::ChoiceCommand& choice, const data::TextCommand* text) {
    MessageRequest request;
    if (text != nullptr) {
        request.speaker = text->speaker;
        request.text = text->text;
    }
    request.choices = choice.options;
    request.cancelChoice = choice.cancel;
    m_messages.open(std::move(request));
    m_waitMessage = true;
    m_pendingChoice = &choice;
}

bool EventInterpreter::execute(const data::EventCommand& command) {
    return std::visit(
        [this](const auto& cmd) -> bool {
            using T = std::decay_t<decltype(cmd)>;
            if constexpr (std::is_same_v<T, data::TextCommand>) {
                showText(cmd);
                return false;
            } else if constexpr (std::is_same_v<T, data::ChoiceCommand>) {
                showChoice(cmd, nullptr);
                return false;
            } else if constexpr (std::is_same_v<T, data::IfCommand>) {
                pushBranch(m_state.check(cmd.condition, m_mapId, m_eventId) ? cmd.thenBranch : cmd.elseBranch);
                return true;
            } else if constexpr (std::is_same_v<T, data::SetSwitchCommand>) {
                m_state.setSwitch(cmd.id, cmd.value);
                return true;
            } else if constexpr (std::is_same_v<T, data::SetVariableCommand>) {
                m_state.setVariable(cmd.id, data::assign(m_state.variable(cmd.id), cmd.op, cmd.value));
                return true;
            } else if constexpr (std::is_same_v<T, data::SelfSwitchCommand>) {
                m_state.setSelfSwitch(m_mapId, m_eventId, cmd.letter, cmd.value);
                return true;
            } else if constexpr (std::is_same_v<T, data::WaitCommand>) {
                m_waitFrames = cmd.frames;
                return false;
            } else {
                static_assert(std::is_same_v<T, data::CommentCommand>);
                return true;
            }
        },
        command.body);
}

} // namespace rccfrg::gameplay
