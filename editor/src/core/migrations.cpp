#include <rccfrg/editor/migrations.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/editor/database_documents.hpp>
#include <rccfrg/editor/json_utils.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/database.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kSlotOrder[] = {"id", "name", "kind"};
constexpr std::string_view kSystemPath = "data/database/system.json";

std::string lowerAscii(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

bool containsAny(std::string_view text, std::initializer_list<std::string_view> parts) {
    return std::any_of(parts.begin(), parts.end(),
                       [&](std::string_view part) { return text.find(part) != std::string_view::npos; });
}

// Ссылка "equipment" в объекте: число или { "id": N, … } (условие). Начальное снаряжение персонажа
// ({ "слот": ID }) сюда не попадает — actors.json не переписывается.
std::optional<int> legacyRef(const JsonDocument& value) {
    if (value.is_number_integer()) {
        return value.get<int>();
    }
    if (value.is_object()) {
        if (const JsonDocument* id = fieldOf(value, "id"); id != nullptr && id->is_number_integer()) {
            return id->get<int>();
        }
    }
    return std::nullopt;
}

class Rewriter {
public:
    explicit Rewriter(const std::map<int, data::ItemKind>& kinds) : m_kinds(kinds) {}

    data::ItemKind kindOf(int id) const {
        const auto it = m_kinds.find(id);
        return it != m_kinds.end() ? it->second : data::ItemKind::Armor;
    }

    // Ключи "equipment" → вид вещи (на том же месте среди ключей). Возвращает число замен.
    int references(JsonDocument& value) const {
        int count = 0;
        if (value.is_array()) {
            for (JsonDocument& child : value) {
                count += references(child);
            }
            return count;
        }
        if (!value.is_object()) {
            return 0;
        }
        for (auto it = value.begin(); it != value.end(); ++it) {
            count += references(*it);
        }
        const JsonDocument* legacy = fieldOf(value, "equipment");
        const std::optional<int> id = legacy != nullptr ? legacyRef(*legacy) : std::nullopt;
        if (!id) {
            return count;
        }
        const std::string key(data::itemKindKey(kindOf(*id)));
        JsonDocument renamed = JsonDocument::object();
        for (auto it = value.begin(); it != value.end(); ++it) {
            renamed[it.key() == "equipment" ? key : it.key()] = std::move(*it);
        }
        value = std::move(renamed);
        return count + 1;
    }

    // {equip:N} в строках → {weapon:N}, {armor:N}, {accessory:N}. Возвращает число замен.
    int markup(JsonDocument& value) const {
        int count = 0;
        if (value.is_structured()) {
            for (JsonDocument& child : value) {
                count += markup(child);
            }
            return count;
        }
        if (!value.is_string()) {
            return 0;
        }
        static constexpr std::string_view kOpen = "{equip:";
        std::string text = value.get<std::string>();
        std::size_t at = 0;
        while ((at = text.find(kOpen, at)) != std::string::npos) {
            std::size_t end = at + kOpen.size();
            while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end])) != 0) {
                ++end;
            }
            if (end == at + kOpen.size() || end >= text.size() || text[end] != '}') {
                at += kOpen.size();
                continue;
            }
            const std::string digits = text.substr(at + kOpen.size(), end - at - kOpen.size());
            const std::string replacement =
                "{" + std::string(data::itemKindKey(kindOf(std::stoi(digits)))) + ":" + digits + "}";
            text.replace(at, end + 1 - at, replacement);
            at += replacement.size();
            ++count;
        }
        if (count > 0) {
            value = text;
        }
        return count;
    }

private:
    const std::map<int, data::ItemKind>& m_kinds;
};

// Плагины проекта, которые упоминают старый API equipment().
std::vector<std::string> pluginsUsingEquipment(EditorProject& project) {
    std::vector<std::string> result;
    const std::filesystem::path root =
        project.paths().root().empty() ? std::filesystem::path(".") : core::fsPath(project.paths().root());
    const std::filesystem::path plugins = root / "plugins";
    std::error_code ec;
    if (!std::filesystem::is_directory(plugins, ec)) {
        return result;
    }
    for (auto it = std::filesystem::recursive_directory_iterator(
             plugins, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file() || it->path().extension() != ".js") {
            continue;
        }
        std::ifstream file(it->path(), std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        if (text.find("equipment(") != std::string::npos) {
            result.push_back(core::utf8Path(it->path().lexically_relative(root))); // ссылки не раскрываются
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

} // namespace

bool hasLegacyEquipment(EditorProject& project) {
    return project.document(kLegacyEquipmentPath) != nullptr;
}

data::ItemKind guessSlotKind(std::string_view id, std::string_view name) {
    const std::string lowerId = lowerAscii(id);
    const std::string lowerName = lowerAscii(name);
    // Русские основы — без первой буквы: «Оружие» и «оружие» совпадают без перевода регистра UTF-8.
    if (lowerId.starts_with("weapon") || containsAny(lowerName, {"weapon", "ружи"})) {
        return data::ItemKind::Weapon;
    }
    if (containsAny(lowerId, {"accessor", "ring", "neck", "amulet", "bracelet", "charm", "jewel", "trinket"}) ||
        containsAny(lowerName, {"accessor", "ксессуар", "ольц", "жерел", "ерьг", "мулет", "раслет", "ерег", "кулон"})) {
        return data::ItemKind::Accessory;
    }
    return data::ItemKind::Armor;
}

std::vector<LegacySlot> legacySlots(EditorProject& project) {
    std::vector<LegacySlot> slots;
    const JsonDocument* system = project.document(kSystemPath);
    const JsonDocument* list = system != nullptr ? fieldOf(*system, "equipSlots") : nullptr;
    if (list == nullptr || !list->is_array()) {
        return slots;
    }
    std::map<std::string, int, std::less<>> counts;
    if (const JsonDocument* legacy = project.document(kLegacyEquipmentPath)) {
        if (const JsonDocument* records = fieldOf(*legacy, "equipment"); records != nullptr && records->is_array()) {
            for (const JsonDocument& record : *records) {
                ++counts[stringOr(record, "slot")];
            }
        }
    }
    for (const JsonDocument& entry : *list) {
        LegacySlot slot;
        slot.id = stringOr(entry, "id");
        slot.name = stringOr(entry, "name", slot.id);
        const std::optional<data::ItemKind> kind = data::itemKindByKey(stringOr(entry, "kind"));
        slot.kind = kind && data::isEquipment(*kind) ? *kind : guessSlotKind(slot.id, project.text(slot.name));
        const auto count = counts.find(slot.id);
        slot.items = count != counts.end() ? count->second : 0;
        slots.push_back(std::move(slot));
    }
    return slots;
}

EquipmentSplit splitLegacyEquipment(EditorProject& project, Transaction& edit, std::span<const LegacySlot> slots) {
    EquipmentSplit result;
    const JsonDocument* legacyDocument = project.document(kLegacyEquipmentPath);
    if (legacyDocument == nullptr) {
        return result;
    }
    const JsonDocument legacy = *legacyDocument;
    const auto slotKind = [&](std::string_view slot) {
        const auto it = std::find_if(slots.begin(), slots.end(), [&](const LegacySlot& s) { return s.id == slot; });
        return it != slots.end() ? it->kind : data::ItemKind::Armor;
    };

    // Вещи — по виду слота, ID сохраняются.
    std::map<int, data::ItemKind> kinds;
    std::vector<JsonDocument> records[data::kItemKindCount];
    if (const JsonDocument* list = fieldOf(legacy, "equipment"); list != nullptr && list->is_array()) {
        for (const JsonDocument& record : *list) {
            const data::ItemKind kind = slotKind(stringOr(record, "slot"));
            kinds[intOr(record, "id", 0)] = kind;
            records[static_cast<std::size_t>(kind)].push_back(record);
        }
    }
    // Файл вида вещей, который не разбирается как JSON, новый раздел с перенесёнными вещами затёр бы при
    // сохранении — перевод ждёт, пока файл не исправят (до правок: ничего не изменено).
    for (const data::ItemKind kind : data::kEquipmentKinds) {
        const std::string path = sectionPath(itemKindSection(kind));
        if (!records[static_cast<std::size_t>(kind)].empty() && project.broken(path)) {
            result.error =
                core::msg("migrations.unparsed",
                          "{0} не разбирается — исправьте его (панель «Проверка» → файл), затем переводите", path);
            return result;
        }
    }
    const Rewriter rewriter(kinds);
    const auto change = [&](const std::string& path, std::optional<JsonDocument> document) {
        edit.touch(path);
        project.setDocument(path, std::move(document));
        result.files.push_back(path);
    };

    // Ссылки и разметка во всех данных проекта (actors.json — только разметка: "equipment" там —
    // начальное снаряжение по слотам, ID в нём верны).
    for (const std::string& path : project.jsonFiles()) {
        if (!path.starts_with("data/") || path == kLegacyEquipmentPath) {
            continue;
        }
        const JsonDocument* current = project.document(path);
        if (current == nullptr) {
            continue;
        }
        JsonDocument document = *current;
        int changes = 0;
        if (path != "data/database/actors.json") {
            const int references = rewriter.references(document);
            result.references += references;
            changes += references;
        }
        const int markup = rewriter.markup(document);
        result.markup += markup;
        changes += markup;
        // Слоты: вид явно у каждого.
        if (path == kSystemPath) {
            if (JsonDocument* list = document.contains("equipSlots") ? &document["equipSlots"] : nullptr;
                list != nullptr && list->is_array()) {
                for (JsonDocument& entry : *list) {
                    const std::string kind(data::itemKindKey(slotKind(stringOr(entry, "id"))));
                    if (stringOr(entry, "kind") != kind) {
                        setOrdered(entry, "kind", kind, kSlotOrder);
                        ++changes;
                    }
                }
            }
        }
        if (changes > 0) {
            change(path, std::move(document));
        }
    }

    // Три файла вместо одного (к уже существующему файлу вида записи добавляются в конец).
    for (const data::ItemKind kind : data::kEquipmentKinds) {
        std::vector<JsonDocument>& list = records[static_cast<std::size_t>(kind)];
        if (list.empty()) {
            continue;
        }
        const DbSection section = itemKindSection(kind);
        const std::string path = sectionPath(section);
        const JsonDocument* existing = project.document(path);
        JsonDocument document = existing != nullptr ? *existing : newSectionDocument(section);
        for (JsonDocument& record : list) {
            result.markup += rewriter.markup(record);
            appendRecord(document, section, std::move(record));
        }
        (kind == data::ItemKind::Weapon  ? result.weapons
         : kind == data::ItemKind::Armor ? result.armors
                                         : result.accessories) = static_cast<int>(list.size());
        change(path, std::move(document));
    }
    change(std::string(kLegacyEquipmentPath), std::nullopt);
    result.plugins = pluginsUsingEquipment(project);
    return result;
}

} // namespace rccfrg::editor
