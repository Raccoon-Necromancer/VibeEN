#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::render {
class Renderer;
}

namespace rccfrg::gameplay {

// Что показать игроку: сообщение, выбор вариантов или сообщение вместе с выбором.
// Тексты — как в данных: ключи "str:" и разметка (docs/architecture/11-ui.md, 11.4) раскрываются
// в интерфейсе.
struct MessageRequest {
    std::string speaker; // пусто — без имени
    std::string text;    // пусто — только выбор
    std::vector<std::string> choices;
    int cancelChoice = -1; // какой вариант выбирает отмена; -1 — отменить нельзя

    [[nodiscard]] bool hasChoices() const noexcept { return !choices.empty(); }
};

// Модель окна сообщений — связь Логики и интерфейса (модуль 4, «Не входит»): логика выставляет
// запрос и ждёт ответа, интерфейс показывает его и возвращает ответ игрока.
class MessageModel {
public:
    // --- сторона логики ---
    void open(MessageRequest request);
    // Запрос открыт или ответ ещё не прочитан: новое сообщение должно подождать.
    [[nodiscard]] bool busy() const noexcept { return m_state != State::Idle; }
    // Ответ интерфейса, если он уже есть: номер варианта или -1 для сообщения без выбора.
    // После чтения модель снова пуста.
    [[nodiscard]] std::optional<int> takeAnswer();
    // Отменить запрос: событие, которое его открыло, остановлено.
    void cancel() noexcept { m_state = State::Idle; }

    // --- сторона интерфейса ---
    // Запрос показан и ждёт ответа игрока.
    [[nodiscard]] bool isOpen() const noexcept { return m_state == State::Open; }
    [[nodiscard]] const MessageRequest& request() const noexcept { return m_request; }
    // Номер запроса: при каждом open() новый и не повторяется между моделями (окно сообщений одно
    // на карту, бой и следующую карту), по нему интерфейс узнаёт новое сообщение.
    [[nodiscard]] std::uint64_t serial() const noexcept { return m_serial; }
    // Игрок дочитал сообщение (choice = -1) или выбрал вариант.
    void answer(int choice);

private:
    enum class State : std::uint8_t { Idle, Open, Answered };

    MessageRequest m_request;
    State m_state = State::Idle;
    int m_answer = -1;
    std::uint64_t m_serial = 0;
};

// Представление модели сообщений. Его реализует интерфейс (модуль ui), карта только вызывает:
// так Логика не зависит от UI, а плеер связывает их.
class MessageView {
public:
    virtual ~MessageView() = default;

    // Логический шаг: посимвольный вывод и ввод игрока. Вызывается каждый шаг, даже без сообщения.
    virtual void update(MessageModel& model) = 0;
    // Отрисовка в проходе интерфейса (Renderer::beginUi уже вызван).
    virtual void draw(render::Renderer& renderer, const MessageModel& model, double alpha) = 0;
};

} // namespace rccfrg::gameplay
