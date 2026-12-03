#pragma once

// Отмена и повтор: каждое действие — шаг истории с изменениями затронутых файлов. Правка документа хранится
// изменёнными местами (diffJson: отрезки массивов и значения), а не документами до и после целиком: карта
// 256×256 в три слоя занимает в памяти 11 МБ, и шаг мазка по ней с документами целиком весил 23 МБ, а
// 200 шагов истории — 4,5 ГБ (замеры M7b). Создание и удаление файла, байты файла с ошибкой JSON — состояния
// файла целиком.

#include <rccfrg/editor/project.hpp>

#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::editor {

struct FileState {
    std::string path;
    std::optional<JsonDocument> content; // nullopt — файла нет
    // Файл не разбирается как JSON (EditorProject::broken): его байты, content — nullopt. Отмена и повтор
    // возвращают их (раньше такой файл в шаге был «файла нет», и отмена удаляла его при сохранении).
    std::optional<std::string> bytes;
};

// Файловая операция шага (решение 2 плана M6e): файл ресурса (не документ JSON) перенесён с from на to
// — на диске сразу; отмена переносит обратно. licenses — переписать путь и в assets/LICENSES.md
// (переименование; удаление в .trash/ строку не трогает).
struct FileMove {
    std::string from;
    std::string to;
    bool licenses = false;
};

// Изменённое место документа JSON. at — путь (JSON Pointer). array — отрезок массива at: элементы
// [index, index + before.size()) заменены на after; иначе — значение at целиком (before и after — по одному).
struct JsonSplice {
    JsonDocument::json_pointer at;
    bool array = false;
    std::size_t index = 0;
    std::vector<JsonDocument> before;
    std::vector<JsonDocument> after;
};

// Документы равны строго: целое и дробное число различаются (1 и 1.0 пишутся по-разному), знаковое и
// беззнаковое целое — нет.
[[nodiscard]] bool identicalJson(const JsonDocument& a, const JsonDocument& b);
// Изменения от a к b: объекты с теми же ключами в том же порядке и массивы той же длины сравниваются вглубь;
// у массива разной длины — отрезок между общими началом и концом; соседние изменённые простые значения
// массива — одним отрезком. Порядок ключей важен (документ пишется в нём): объект с другими ключами — значение
// целиком. Пусто — документы равны.
[[nodiscard]] std::vector<JsonSplice> diffJson(const JsonDocument& a, const JsonDocument& b);
// Применить изменения к документу: назад (forward = false — от after к before, в обратном порядке) или вперёд.
// Сначала сверяется, что в документе сейчас то, что изменения ожидают (after для отмены, before для повтора);
// не то (файл изменён вне редактора) — false, документ не тронут.
bool applyJsonSplices(JsonDocument& document, const std::vector<JsonSplice>& splices, bool forward);

// Изменение файла в шаге: правка документа — splices; создание, удаление и байты файла с ошибкой JSON (whole) —
// состояния before и after целиком.
struct FileChange {
    std::string path;
    bool whole = false;
    std::vector<JsonSplice> splices;
    FileState before;
    FileState after;
};

struct EditStep {
    std::string label;
    // По порядку правок: шаги серии добавляют свои изменения в конец (отмена — с конца).
    std::vector<FileChange> changes;
    // Ключ серии: шаг с тем же ключом, что у последнего в истории, сливается с ним (серия нажатий
    // стрелок у кадра — один шаг, как мазок кисти; решение 8 плана M6c). Пусто — не сливается.
    std::string series;
    // Файловые операции (по порядку). Шаг с ними после отмены и повтора сразу записывает свои документы
    // на диск: ссылки в данных на диске всегда совпадают с файлами.
    std::vector<FileMove> moves;
    // Шаг сразу записан на диск (переименование ресурса — и то, где JSON идёт документом, без файловых
    // операций): отмена и повтор тоже сразу записывают его документы, как у шага с файловыми операциями.
    // Раньше отмена такого переименования возвращала файл только в память, и следующая отмена — переноса
    // файла — не находила его на диске: шаг застревал в истории.
    bool saved = false;
};

// Перенести файл проекта (пути от корня) на диске — EditorProject::moveFile (документ в памяти идёт за
// файлом); licenses — путь переписывается и в assets/LICENSES.md. false — не вышло (текст в error).
bool moveProjectFile(EditorProject& project, const FileMove& move, std::string& error);

class History {
public:
    static constexpr std::size_t kMaxSteps = 200;

    void push(EditStep step);
    [[nodiscard]] bool canUndo() const noexcept { return !m_undo.empty(); }
    [[nodiscard]] bool canRedo() const noexcept { return !m_redo.empty(); }
    [[nodiscard]] const std::string& undoLabel() const;
    [[nodiscard]] const std::string& redoLabel() const;
    // Затронутые файлы последнего отменённого или повторённого шага — чтобы обновить их отображение.
    // Файловая операция шага не удалась — шаг остаётся на месте, причина — в lastError().
    const std::vector<std::string>& undo(EditorProject& project);
    const std::vector<std::string>& redo(EditorProject& project);
    [[nodiscard]] const std::string& lastError() const noexcept { return m_error; }
    void clear();
    [[nodiscard]] std::size_t size() const noexcept { return m_undo.size(); }

private:
    void saveStep(EditorProject& project, const EditStep& step);

    std::string m_error;
    std::deque<EditStep> m_undo;
    std::vector<EditStep> m_redo;
    std::vector<std::string> m_touched;
};

// Правка: запоминает файлы до неё, после commit() кладёт шаг в историю (если что-то изменилось).
//
//   Transaction edit(project, "Карандаш", {mapPath});
//   ... project.edit(mapPath) ...
//   edit.commit(history);
class Transaction {
public:
    Transaction() = default;
    Transaction(EditorProject& project, std::string label, const std::vector<std::string>& paths);

    [[nodiscard]] bool active() const noexcept { return m_project != nullptr; }
    // Серия правок (EditStep::series): шаги с одним ключом подряд сливаются в один.
    void setSeries(std::string series) { m_step.series = std::move(series); }
    // Добавить файл, который тоже будет изменён (до первой его правки).
    void touch(const std::string& path);
    // Файл уже перенесён на диске (moveProjectFile) — операция шага.
    void addMove(FileMove move) { m_step.moves.push_back(std::move(move)); }
    // Документы шага записываются на диск сразу после commit() (EditStep::saved).
    void setSaved() { m_step.saved = true; }
    // Документы шага (их пути) — для записи на диск.
    [[nodiscard]] std::vector<std::string> paths() const;
    // true — шаг добавлен (файлы действительно изменились).
    bool commit(History& history);
    // Вернуть файлы как были и ничего не добавлять в историю.
    void cancel();

private:
    EditorProject* m_project = nullptr;
    EditStep m_step;
    std::vector<FileState> m_before; // затронутые файлы до правки (до commit — для отмены транзакции и сравнения)
};

} // namespace rccfrg::editor
