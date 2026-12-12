#pragma once

// Команды редактора через ввод процесса (плейтест, решение 4 плана M6e). Редактор пишет плееру строки:
//
//   reload<TAB>data/maps/meadow.json<TAB>data/database/items.json
//
// — перезагрузить данные игры (файлы — что сохранено, для сообщения в логе; без файлов — «Обновить
// запущенную игру» без сохранения);
//
//   record<TAB>/путь/rec-20261211-153000.rccrec
//
// — записывать ввод в этот файл с текущего места (M16c, «Игра → Записать ввод» при идущем плейтесте). Строки читает
// отдельный поток: чтение ввода блокируется, а главный цикл не ждёт. Поток не останавливается (ввод закроется вместе с
// редактором), поэтому всё общее с ним — в отдельном объекте, который живёт, пока жив хоть один из них.

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::player {

struct PlayerCommand {
    enum class Kind { Reload, Record };
    Kind kind = Kind::Reload;
    std::vector<std::string> files; // Record — один файл записи
};

// Разобрать строку команды; nullopt — не команда (пустая строка, неизвестное слово — в лог).
[[nodiscard]] std::optional<PlayerCommand> parsePlayerCommand(std::string_view line);

class CommandInput {
public:
    // Начать читать стандартный ввод.
    CommandInput();
    ~CommandInput();
    CommandInput(const CommandInput&) = delete;
    CommandInput& operator=(const CommandInput&) = delete;

    // Строки, прочитанные с прошлого вызова.
    [[nodiscard]] std::vector<std::string> take();

private:
    struct Shared {
        std::mutex mutex;
        std::vector<std::string> lines;
    };
    std::shared_ptr<Shared> m_shared;
};

} // namespace rccfrg::player
