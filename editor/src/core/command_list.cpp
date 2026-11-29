#include <rccfrg/editor/command_list.hpp>
#include <rccfrg/editor/command_table.hpp>

#include <algorithm>

namespace rccfrg::editor {

namespace {

JsonPointer appendPath(JsonPointer pointer, std::string_view path) {
    while (!path.empty()) {
        const std::size_t slash = path.find('/');
        pointer /= std::string(path.substr(0, slash));
        path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
    }
    return pointer;
}

void appendRows(const JsonDocument& root, const JsonPointer& list, int indent, std::vector<CommandRow>& rows) {
    const JsonDocument* array = resolve(root, list);
    const std::size_t count = array != nullptr && array->is_array() ? array->size() : 0;
    for (std::size_t i = 0; i < count; ++i) {
        const JsonPointer pointer = list / i;
        CommandRow row;
        row.kind = CommandRow::Kind::Command;
        row.indent = indent;
        row.list = list;
        row.index = i;
        row.command = pointer;
        rows.push_back(row);

        const JsonDocument& command = (*array)[i];
        bool header = false;
        const std::vector<BranchDesc> branches = commandBranches(command, header);
        if (branches.empty()) {
            continue;
        }
        for (std::size_t b = 0; b < branches.size(); ++b) {
            const BranchDesc& branch = branches[b];
            const std::string firstKey = branch.path.substr(0, branch.path.find('/'));
            if (!branch.always && fieldOf(command, firstKey) == nullptr) {
                continue;
            }
            const JsonPointer branchList = appendPath(pointer, branch.path);
            if (!(header && b == 0)) {
                CommandRow start;
                start.kind = CommandRow::Kind::Branch;
                start.indent = indent;
                start.list = branchList;
                start.command = pointer;
                start.branch = branch.path;
                start.term = branch.term;
                start.label = branch.label;
                rows.push_back(start);
            }
            appendRows(root, branchList, indent + 1, rows);
        }
        CommandRow end;
        end.kind = CommandRow::Kind::End;
        end.indent = indent;
        end.list = list;
        end.index = i;
        end.command = pointer;
        end.term = std::string(blockEndTerm(stringOr(command, "cmd")));
        rows.push_back(end);
    }
    CommandRow insert;
    insert.kind = CommandRow::Kind::Insert;
    insert.indent = indent;
    insert.list = list;
    insert.index = count;
    rows.push_back(insert);
}

// Список по указателю; нет — создаётся в объекте-родителе. nullptr — родителя нет или это не объект.
JsonDocument* listFor(JsonDocument& root, const JsonPointer& list) {
    if (JsonDocument* existing = resolve(root, list)) {
        return existing->is_array() ? existing : nullptr;
    }
    if (list.empty()) {
        return nullptr;
    }
    JsonDocument* parent = resolve(root, list.parent_pointer());
    if (parent == nullptr || !parent->is_object()) {
        return nullptr;
    }
    JsonDocument& created = (*parent)[list.back()];
    created = JsonDocument::array();
    return &created;
}

} // namespace

std::vector<CommandRow> commandRows(const JsonDocument& root, const JsonPointer& list) {
    std::vector<CommandRow> rows;
    appendRows(root, list, 0, rows);
    return rows;
}

int rowForEnginePath(const std::vector<CommandRow>& rows, std::string_view path) {
    const std::optional<JsonPointer> target = pointerFromEnginePath(path);
    if (!target) {
        return -1;
    }
    int best = -1;
    std::size_t bestDepth = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const CommandRow& row = rows[i];
        if (row.kind != CommandRow::Kind::Command || !pointerStartsWith(*target, row.command)) {
            continue;
        }
        const std::size_t depth = pointerTokens(row.command).size();
        if (best < 0 || depth > bestDepth) {
            best = static_cast<int>(i);
            bestDepth = depth;
        }
    }
    return best;
}

void insertCommands(JsonDocument& root, const JsonPointer& list, std::size_t index, const JsonDocument& items) {
    JsonDocument* array = listFor(root, list);
    if (array == nullptr || !items.is_array()) {
        return;
    }
    index = std::min(index, array->size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        array->insert(array->begin() + static_cast<std::ptrdiff_t>(index + i), items[i]);
    }
}

std::size_t removeCommands(JsonDocument& root, const JsonPointer& list, std::size_t index, std::size_t count) {
    JsonDocument* array = resolve(root, list);
    if (array == nullptr || !array->is_array() || index >= array->size()) {
        return 0;
    }
    count = std::min(count, array->size() - index);
    array->erase(array->begin() + static_cast<std::ptrdiff_t>(index),
                 array->begin() + static_cast<std::ptrdiff_t>(index + count));
    return count;
}

JsonDocument copyCommands(const JsonDocument& root, const JsonPointer& list, std::size_t index, std::size_t count) {
    JsonDocument items = JsonDocument::array();
    const JsonDocument* array = resolve(root, list);
    if (array == nullptr || !array->is_array()) {
        return items;
    }
    for (std::size_t i = index; i < array->size() && i < index + count; ++i) {
        items.push_back((*array)[i]);
    }
    return items;
}

bool moveCommands(JsonDocument& root, const JsonPointer& from, std::size_t index, std::size_t count,
                  const JsonPointer& to, std::size_t toIndex, JsonPointer* newList, std::size_t* newIndex) {
    const JsonDocument* source = resolve(root, from);
    if (source == nullptr || !source->is_array() || index >= source->size() || count == 0) {
        return false;
    }
    count = std::min(count, source->size() - index);
    for (std::size_t k = index; k < index + count; ++k) {
        if (pointerStartsWith(to, from / k)) {
            return false; // внутрь самих себя
        }
    }
    // Куда после удаления: номера в пути до списка to и в самом списке могут сдвинуться.
    std::vector<std::string> fromTokens = pointerTokens(from);
    std::vector<std::string> toTokens = pointerTokens(to);
    const bool sameList = fromTokens == toTokens;
    if (!sameList && pointerStartsWith(to, from) && toTokens.size() > fromTokens.size()) {
        std::string& token = toTokens[fromTokens.size()];
        const std::size_t position = std::stoul(token);
        if (position >= index + count) {
            token = std::to_string(position - count);
        }
    }
    if (sameList) {
        if (toIndex >= index + count) {
            toIndex -= count;
        } else if (toIndex > index) {
            toIndex = index;
        }
    }
    const JsonDocument items = copyCommands(root, from, index, count);
    removeCommands(root, from, index, count);
    const JsonPointer target = pointerFromTokens(toTokens);
    JsonDocument* array = listFor(root, target);
    if (array == nullptr) {
        insertCommands(root, from, index, items); // вернуть как было
        return false;
    }
    toIndex = std::min(toIndex, array->size());
    insertCommands(root, target, toIndex, items);
    if (newList != nullptr) {
        *newList = target;
    }
    if (newIndex != nullptr) {
        *newIndex = toIndex;
    }
    return true;
}

void setChoiceOptions(JsonDocument& command, const std::vector<std::string>& options) {
    static constexpr std::string_view kOrder[] = {"cmd", "options", "cancel", "branches"};
    JsonDocument list = JsonDocument::array();
    for (const std::string& option : options) {
        list.push_back(option);
    }
    setOrdered(command, "options", std::move(list), kOrder);
    JsonDocument branches = command.contains("branches") && command["branches"].is_array() ? command["branches"]
                                                                                           : JsonDocument::array();
    while (branches.size() > options.size()) {
        branches.erase(branches.size() - 1);
    }
    while (branches.size() < options.size()) {
        branches.push_back(JsonDocument::array());
    }
    setOrdered(command, "branches", std::move(branches), kOrder);
    if (const JsonDocument* cancel = fieldOf(command, "cancel");
        cancel != nullptr && cancel->is_number_integer() && cancel->get<int>() >= static_cast<int>(options.size())) {
        command.erase("cancel");
    }
}

} // namespace rccfrg::editor
