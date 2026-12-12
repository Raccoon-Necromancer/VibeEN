#include <rccfrg/editor/references.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/editor/command_table.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/data/strings.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#include <type_traits>

namespace rccfrg::editor {

namespace {

// Обход ссылок для документа и константного документа: Json — JsonDocument или const JsonDocument.
template <typename Json> class Walker {
public:
    using Visit = std::function<void(RefKind, Json&, const JsonPointer&)>;

    Walker(Visit visit, SlotKindOf slotKind) : m_visit(std::move(visit)), m_slotKind(std::move(slotKind)) {
        if (!m_slotKind) {
            m_slotKind = [](std::string_view slot) { return data::defaultSlotKind(slot); };
        }
    }

    void file(std::string_view path, Json& document) {
        if (!document.is_object()) {
            return;
        }
        if (path.starts_with("data/maps/")) {
            if (path != "data/maps/index.json") {
                map(document);
            }
        } else if (path.starts_with("data/common-events/")) {
            if (path != "data/common-events/index.json") {
                ref(RefKind::Switch, document, JsonPointer(), "switch");
                commandList(document, JsonPointer(), "commands");
            }
        } else if (const std::optional<DbSection> section = sectionByPath(path)) {
            database(*section, document);
        }
    }

private:
    // Поле key объекта object (по указателю at) — ссылка kind. Объект { "id": … } — ссылка в "id".
    void ref(RefKind kind, Json& object, const JsonPointer& at, std::string_view key, bool allowObject = false) {
        if (!object.is_object()) {
            return;
        }
        const auto it = object.find(key);
        if (it == object.end()) {
            return;
        }
        const JsonPointer pointer = at / std::string(key);
        Json& value = *it;
        if (allowObject && value.is_object()) {
            ref(kind, value, pointer, "id");
            return;
        }
        if (value.is_number_integer() || value.is_string()) {
            m_visit(kind, value, pointer);
        }
    }

    // Вещь в объекте: одно из полей "item", "weapon", "armor", "accessory".
    void itemRefs(Json& object, const JsonPointer& at, bool allowObject = false) {
        for (std::size_t k = 0; k < data::kItemKindCount; ++k) {
            const auto kind = static_cast<data::ItemKind>(k);
            ref(refKindOf(kind), object, at, data::itemKindKey(kind), allowObject);
        }
    }

    // Каждый элемент массива object[key] — ссылка kind.
    void refArray(RefKind kind, Json& object, const JsonPointer& at, std::string_view key) {
        if (!object.is_object()) {
            return;
        }
        const auto it = object.find(key);
        if (it == object.end() || !it->is_array()) {
            return;
        }
        for (std::size_t i = 0; i < it->size(); ++i) {
            Json& value = (*it)[i];
            if (value.is_number_integer()) {
                m_visit(kind, value, at / std::string(key) / i);
            }
        }
    }

    // Каждый элемент массива object[key] — объект: f(элемент, указатель).
    template <typename F> void eachObject(Json& object, const JsonPointer& at, std::string_view key, F&& f) {
        if (!object.is_object()) {
            return;
        }
        const auto it = object.find(key);
        if (it == object.end() || !it->is_array()) {
            return;
        }
        for (std::size_t i = 0; i < it->size(); ++i) {
            Json& entry = (*it)[i];
            if (entry.is_object()) {
                f(entry, at / std::string(key) / i);
            }
        }
    }

    template <typename F> void child(Json& object, const JsonPointer& at, std::string_view key, F&& f) {
        if (!object.is_object()) {
            return;
        }
        const auto it = object.find(key);
        if (it != object.end() && it->is_object()) {
            f(*it, at / std::string(key));
        }
    }

    // --- события

    void map(Json& document) {
        eachObject(document, JsonPointer(), "events", [&](Json& event, const JsonPointer& eventAt) {
            eachObject(event, eventAt, "pages", [&](Json& page, const JsonPointer& pageAt) {
                child(page, pageAt, "conditions",
                      [&](Json& condition, const JsonPointer& at) { this->condition(condition, at); });
                nonZeroRef(RefKind::Particle, page, pageAt, "particles");
                commandList(page, pageAt, "commands");
            });
        });
        child(document, JsonPointer(), "encounters", [&](Json& encounters, const JsonPointer& at) {
            eachObject(encounters, at, "troops",
                       [&](Json& entry, const JsonPointer& entryAt) { ref(RefKind::Troop, entry, entryAt, "troop"); });
        });
        // Погода карты — эффект частиц (M13b).
        child(document, JsonPointer(), "weather",
              [&](Json& weather, const JsonPointer& at) { nonZeroRef(RefKind::Particle, weather, at, "effect"); });
    }

    // Условие страницы или команды "if".
    void condition(Json& condition, const JsonPointer& at) {
        ref(RefKind::Switch, condition, at, "switch", true);
        ref(RefKind::Variable, condition, at, "variable", true);
        itemRefs(condition, at, true);
        ref(RefKind::Actor, condition, at, "actor", true);
    }

    void commandList(Json& owner, const JsonPointer& at, std::string_view key) {
        if (!owner.is_object()) {
            return;
        }
        const auto it = owner.find(key);
        if (it == owner.end() || !it->is_array()) {
            return;
        }
        list(*it, at / std::string(key));
    }

    void list(Json& commands, const JsonPointer& at) {
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (commands[i].is_object()) {
                command(commands[i], at / i);
            }
        }
    }

    void command(Json& command, const JsonPointer& at) {
        const std::string id = stringOr(command, "cmd");
        if (const CommandDesc* desc = findCommand(id)) {
            for (const FieldDesc& field : desc->fields) {
                switch (field.kind) {
                case FieldKind::Switch:
                    ref(RefKind::Switch, command, at, field.key);
                    break;
                case FieldKind::Variable:
                    ref(RefKind::Variable, command, at, field.key);
                    break;
                case FieldKind::Actor:
                case FieldKind::ActorOrParty:
                    intRef(RefKind::Actor, command, at, field.key);
                    break;
                case FieldKind::BattlerTarget:
                    intRef(RefKind::Actor, command, at, "actor");
                    break;
                case FieldKind::ItemOrEquipment:
                    itemRefs(command, at);
                    break;
                case FieldKind::Troop:
                    ref(RefKind::Troop, command, at, field.key);
                    break;
                case FieldKind::State:
                    ref(RefKind::State, command, at, field.key);
                    break;
                case FieldKind::CommonEvent:
                    ref(RefKind::CommonEvent, command, at, field.key);
                    break;
                case FieldKind::Map:
                    ref(RefKind::Map, command, at, field.key);
                    break;
                case FieldKind::ParticleEffect:
                case FieldKind::WeatherEffect:
                    nonZeroRef(RefKind::Particle, command, at, field.key); // 0 — все частицы цели
                    break;
                default:
                    break;
                }
            }
        }
        if (id == "if") {
            child(command, at, "cond",
                  [&](Json& condition, const JsonPointer& condAt) { this->condition(condition, condAt); });
        } else if (id == "shop") {
            eachObject(command, at, "goods", [&](Json& good, const JsonPointer& goodAt) { itemRefs(good, goodAt); });
        }
        // Вложенные списки команд: then, else, commands, win, escape, lose и ветви выбора.
        for (auto it = command.begin(); it != command.end(); ++it) {
            Json& value = *it;
            if (!value.is_array()) {
                continue;
            }
            const JsonPointer listAt = at / it.key();
            if (it.key() == "branches") {
                for (std::size_t b = 0; b < value.size(); ++b) {
                    if (value[b].is_array()) {
                        list(value[b], listAt / b);
                    }
                }
            } else if (!value.empty() && value.front().is_object() && value.front().contains("cmd")) {
                list(value, listAt);
            }
        }
    }

    // Числовая ссылка, кроме 0 (0 — «нет» или «все»).
    void nonZeroRef(RefKind kind, Json& object, const JsonPointer& at, std::string_view key) {
        const auto it = object.find(key);
        if (it != object.end() && it->is_number_integer() && it->template get<int>() != 0) {
            m_visit(kind, *it, at / std::string(key));
        }
    }

    // Числовая ссылка (строка у этих полей — "party" или "all", не ссылка).
    void intRef(RefKind kind, Json& object, const JsonPointer& at, std::string_view key) {
        const auto it = object.find(key);
        if (it != object.end() && it->is_number_integer()) {
            m_visit(kind, *it, at / std::string(key));
        }
    }

    // --- база данных

    void traits(Json& record, const JsonPointer& at) {
        eachObject(record, at, "traits",
                   [&](Json& trait, const JsonPointer& traitAt) { ref(RefKind::State, trait, traitAt, "state"); });
    }

    void effects(Json& record, const JsonPointer& at) {
        eachObject(record, at, "effects", [&](Json& effect, const JsonPointer& effectAt) {
            if (stringOr(effect, "type") == "common-event") {
                ref(RefKind::CommonEvent, effect, effectAt, "id");
            }
            ref(RefKind::State, effect, effectAt, "state");
            ref(RefKind::Skill, effect, effectAt, "skill");
        });
    }

    void database(DbSection section, Json& document) {
        const DbSectionDesc& desc = sectionDesc(section);
        if (section == DbSection::System) {
            refArray(RefKind::Actor, document, JsonPointer(), "party");
            child(document, JsonPointer(), "battle", [&](Json& battle, const JsonPointer& at) {
                ref(RefKind::Skill, battle, at, "attackSkill");
                ref(RefKind::State, battle, at, "knockoutState");
                ref(RefKind::Animation, battle, at, "attackAnimation");
            });
            return;
        }
        if (!desc.isList()) {
            return;
        }
        eachObject(document, JsonPointer(), desc.listKey, [&](Json& record, const JsonPointer& at) {
            switch (section) {
            case DbSection::Actors:
                ref(RefKind::Class, record, at, "class");
                child(record, at, "equipment", [&](Json& equipment, const JsonPointer& equipmentAt) {
                    for (auto it = equipment.begin(); it != equipment.end(); ++it) {
                        if (it->is_number_integer()) {
                            m_visit(refKindOf(m_slotKind(it.key())), *it, equipmentAt / it.key());
                        }
                    }
                });
                refArray(RefKind::Skill, record, at, "skills");
                traits(record, at);
                break;
            case DbSection::Classes:
                eachObject(record, at, "learnings", [&](Json& learning, const JsonPointer& learningAt) {
                    ref(RefKind::Skill, learning, learningAt, "skill");
                });
                traits(record, at);
                break;
            case DbSection::Items:
            case DbSection::Skills:
                effects(record, at);
                ref(RefKind::Animation, record, at, "animation");
                break;
            case DbSection::Weapons:
            case DbSection::Armors:
            case DbSection::Accessories:
                refArray(RefKind::Class, record, at, "classes");
                traits(record, at);
                ref(RefKind::Animation, record, at, "animation");
                break;
            case DbSection::Enemies:
                eachObject(record, at, "drops", [&](Json& drop, const JsonPointer& dropAt) { itemRefs(drop, dropAt); });
                eachObject(record, at, "actions", [&](Json& action, const JsonPointer& actionAt) {
                    ref(RefKind::Skill, action, actionAt, "skill");
                    child(action, actionAt, "condition", [&](Json& condition, const JsonPointer& condAt) {
                        ref(RefKind::State, condition, condAt, "state");
                        ref(RefKind::Switch, condition, condAt, "switch", true);
                    });
                });
                traits(record, at);
                ref(RefKind::Animation, record, at, "attackAnimation");
                break;
            case DbSection::Troops:
                eachObject(record, at, "members", [&](Json& member, const JsonPointer& memberAt) {
                    ref(RefKind::Enemy, member, memberAt, "enemy");
                });
                eachObject(record, at, "pages", [&](Json& page, const JsonPointer& pageAt) {
                    child(page, pageAt, "conditions", [&](Json& condition, const JsonPointer& condAt) {
                        ref(RefKind::Switch, condition, condAt, "switch", true);
                        child(condition, condAt, "actorHp", [&](Json& actorHp, const JsonPointer& hpAt) {
                            ref(RefKind::Actor, actorHp, hpAt, "actor");
                        });
                    });
                    commandList(page, pageAt, "commands");
                });
                break;
            case DbSection::States:
                traits(record, at);
                break;
            case DbSection::Sets:
                eachObject(record, at, "items", [&](Json& item, const JsonPointer& itemAt) { itemRefs(item, itemAt); });
                traits(record, at);
                break;
            default:
                break;
            }
        });
    }

    Visit m_visit;
    SlotKindOf m_slotKind;
};

bool sameRef(const JsonDocument& value, int id) {
    return value.is_number_integer() && value.get<int>() == id;
}

// Строки документа, для которых match(строка) — true: f(указатель). Путь копится ключами и номерами,
// указатель собирается только для подошедшей строки (M7b: указатель на каждый элемент — на каждый тайл
// большой карты — был основной долей времени поиска).
struct PathStep {
    const std::string* key = nullptr; // nullptr — элемент массива index
    std::size_t index = 0;
};

template <typename Match, typename F>
void eachStringWhere(const JsonDocument& value, std::vector<PathStep>& path, const Match& match, F&& f) {
    if (value.is_string()) {
        const std::string& text = value.get_ref<const std::string&>();
        if (match(text)) {
            JsonPointer at;
            for (const PathStep& step : path) {
                if (step.key != nullptr) {
                    at /= *step.key;
                } else {
                    at /= step.index;
                }
            }
            f(at);
        }
    } else if (value.is_object()) {
        for (auto it = value.begin(); it != value.end(); ++it) {
            path.push_back({&it.key(), 0});
            eachStringWhere(*it, path, match, f);
            path.pop_back();
        }
    } else if (value.is_array()) {
        for (std::size_t i = 0; i < value.size(); ++i) {
            if (value[i].is_structured() || value[i].is_string()) {
                path.push_back({nullptr, i});
                eachStringWhere(value[i], path, match, f);
                path.pop_back();
            }
        }
    }
}

template <typename Match, typename F> void eachStringWhere(const JsonDocument& document, const Match& match, F&& f) {
    std::vector<PathStep> path;
    eachStringWhere(document, path, match, f);
}

// Все строки документа: f(строка).
template <typename F> void eachString(const JsonDocument& value, F&& f) {
    if (value.is_string()) {
        f(value.get_ref<const std::string&>());
    } else if (value.is_object()) {
        for (const JsonDocument& child : value) {
            eachString(child, f);
        }
    } else if (value.is_array()) {
        for (const JsonDocument& child : value) {
            if (child.is_structured() || child.is_string()) {
                eachString(child, f);
            }
        }
    }
}

// Разметка {var:имя} в тексте: каждое имя — один раз на строку (как место у nameUses).
void countVarMarkup(const std::string& text, NameUseCounts& counts) {
    constexpr std::string_view kOpen = "{var:";
    std::vector<std::string_view> seen;
    for (std::size_t at = text.find(kOpen); at != std::string::npos; at = text.find(kOpen, at + kOpen.size())) {
        const std::size_t begin = at + kOpen.size();
        const std::size_t end = text.find('}', begin);
        if (end == std::string::npos) {
            break;
        }
        const std::string_view name(text.data() + begin, end - begin);
        if (name.empty() || std::find(seen.begin(), seen.end(), name) != seen.end()) {
            continue;
        }
        seen.push_back(name);
        if (const auto it = counts.find(name); it != counts.end()) {
            ++it->second;
        } else {
            counts.emplace(std::string(name), 1);
        }
    }
}

// Заменить во всех строках документа from на to. true — что-то заменено.
bool replaceInStrings(JsonDocument& value, const std::string& from, const std::string& to) {
    bool changed = false;
    if (value.is_string()) {
        std::string text = value.get<std::string>();
        std::size_t at = 0;
        while ((at = text.find(from, at)) != std::string::npos) {
            text.replace(at, from.size(), to);
            at += to.size();
            changed = true;
        }
        if (changed) {
            value = text;
        }
    } else if (value.is_structured()) {
        for (JsonDocument& child : value) {
            changed = replaceInStrings(child, from, to) || changed;
        }
    }
    return changed;
}

std::string_view namesKey(NameKind kind) {
    return kind == NameKind::Variable ? "variables" : "switches";
}

} // namespace

std::optional<RefKind> refKindOf(DbSection section) {
    switch (section) {
    case DbSection::Actors:
        return RefKind::Actor;
    case DbSection::Classes:
        return RefKind::Class;
    case DbSection::Items:
        return RefKind::Item;
    case DbSection::Weapons:
        return RefKind::Weapon;
    case DbSection::Armors:
        return RefKind::Armor;
    case DbSection::Accessories:
        return RefKind::Accessory;
    case DbSection::Skills:
        return RefKind::Skill;
    case DbSection::Enemies:
        return RefKind::Enemy;
    case DbSection::Troops:
        return RefKind::Troop;
    case DbSection::States:
        return RefKind::State;
    case DbSection::Animations:
        return RefKind::Animation;
    case DbSection::Particles:
        return RefKind::Particle;
    case DbSection::Sets:
    case DbSection::System:
    case DbSection::Names:
        break;
    }
    return std::nullopt;
}

RefKind refKindOf(data::ItemKind kind) noexcept {
    switch (kind) {
    case data::ItemKind::Weapon:
        return RefKind::Weapon;
    case data::ItemKind::Armor:
        return RefKind::Armor;
    case data::ItemKind::Accessory:
        return RefKind::Accessory;
    case data::ItemKind::Item:
        break;
    }
    return RefKind::Item;
}

void forEachRef(std::string_view path, JsonDocument& document, const RefVisitor& visit, const SlotKindOf& slotKind) {
    Walker<JsonDocument>(visit, slotKind).file(path, document);
}

void forEachRef(std::string_view path, const JsonDocument& document, const ConstRefVisitor& visit,
                const SlotKindOf& slotKind) {
    Walker<const JsonDocument>(visit, slotKind).file(path, document);
}

namespace {

std::vector<DataSite> refUses(EditorProject& project, RefKind kind, int id) {
    std::vector<DataSite> uses;
    const data::SystemDef& system = project.game().database.system;
    const SlotKindOf slotKind = [&system](std::string_view slot) { return system.slotKind(slot); };
    for (const std::string& path : project.jsonFiles()) {
        const JsonDocument* document = project.document(path);
        if (document == nullptr) {
            continue;
        }
        forEachRef(
            path, *document,
            [&](RefKind found, const JsonDocument& value, const JsonPointer& at) {
                if (found == kind && sameRef(value, id)) {
                    uses.push_back({path, at});
                }
            },
            slotKind);
    }
    return uses;
}

} // namespace

std::vector<DataSite> recordUses(EditorProject& project, DbSection section, int id) {
    const std::optional<RefKind> kind = refKindOf(section);
    return kind ? refUses(project, *kind, id) : std::vector<DataSite>{};
}

std::vector<DataSite> nameUses(EditorProject& project, NameKind kind, std::string_view name) {
    std::vector<DataSite> uses;
    if (name.empty()) {
        return uses;
    }
    const RefKind refKind = kind == NameKind::Variable ? RefKind::Variable : RefKind::Switch;
    const std::string markup = "{var:" + std::string(name) + "}";
    for (const std::string& path : project.jsonFiles()) {
        const JsonDocument* document = project.document(path);
        if (document == nullptr) {
            continue;
        }
        forEachRef(path, *document, [&](RefKind found, const JsonDocument& value, const JsonPointer& at) {
            if (found == refKind && value.is_string() && value.get<std::string>() == name) {
                uses.push_back({path, at});
            }
        });
        if (kind == NameKind::Variable) {
            eachStringWhere(
                *document, [&](const std::string& text) { return text.find(markup) != std::string::npos; },
                [&](const JsonPointer& at) { uses.push_back({path, at}); });
        }
    }
    return uses;
}

NameUseCounts nameUseCounts(EditorProject& project, NameKind kind) {
    NameUseCounts counts;
    const RefKind refKind = kind == NameKind::Variable ? RefKind::Variable : RefKind::Switch;
    for (const std::string& path : project.jsonFiles()) {
        const JsonDocument* document = project.document(path);
        if (document == nullptr) {
            continue;
        }
        forEachRef(path, *document, [&](RefKind found, const JsonDocument& value, const JsonPointer&) {
            if (found == refKind && value.is_string() && !value.get_ref<const std::string&>().empty()) {
                ++counts[value.get_ref<const std::string&>()];
            }
        });
        if (kind == NameKind::Variable) {
            eachString(*document, [&](const std::string& text) { countVarMarkup(text, counts); });
        }
    }
    return counts;
}

bool setName(EditorProject& project, Transaction& edit, NameKind kind, int id, const std::string& name,
             std::string& error) {
    if (!name.empty() && !data::validGameName(name)) {
        error = core::msg("db.gameName", "имя — латинские буквы, цифры и «_», не с цифры");
        return false;
    }
    const std::string path(kNamesPath);
    if (project.broken(path)) {
        // Раньше вместо файла с ошибкой создавался новый — все имена пропадали при сохранении.
        error = core::msg("editor.unparsed", "{0} не разбирается — исправьте его (панель «Проверка» → файл)", path);
        return false;
    }
    const JsonDocument* current = project.document(path);
    std::string oldName;
    if (current != nullptr) {
        if (const JsonDocument* table = fieldOf(*current, namesKey(kind)); table != nullptr && table->is_object()) {
            for (auto it = table->begin(); it != table->end(); ++it) {
                if (!it->is_string()) {
                    continue;
                }
                if (it.key() == std::to_string(id)) {
                    oldName = it->get<std::string>();
                } else if (!name.empty() && it->get<std::string>() == name) {
                    error = core::msg("db.nameTaken", "имя \"{0}\" уже занято номером {1}", name, it.key());
                    return false;
                }
            }
        }
    }
    if (oldName == name) {
        return true;
    }

    // Ссылки по старому имени: какие файлы меняются (до правки — для истории).
    std::set<std::string> files;
    if (!oldName.empty()) {
        for (const DataSite& use : nameUses(project, kind, oldName)) {
            files.insert(use.file);
        }
    }
    edit.touch(path);
    for (const std::string& file : files) {
        edit.touch(file);
    }

    // names.json: новый файл, если его ещё нет.
    if (project.document(path) == nullptr) {
        project.setDocument(path, newSectionDocument(DbSection::Names));
    }
    JsonDocument* names = project.edit(path);
    if (names == nullptr || !names->is_object()) {
        error = core::msg("editor.notObject", "{0}: не JSON-объект", path);
        return false;
    }
    JsonDocument& table = (*names)[std::string(namesKey(kind))];
    if (!table.is_object()) {
        table = JsonDocument::object();
    }
    if (name.empty()) {
        table.erase(std::to_string(id));
    } else if (table.contains(std::to_string(id))) {
        table[std::to_string(id)] = name;
    } else {
        // По порядку номеров.
        JsonDocument sorted = JsonDocument::object();
        bool inserted = false;
        for (auto it = table.begin(); it != table.end(); ++it) {
            if (!inserted && std::atoi(it.key().c_str()) > id) {
                sorted[std::to_string(id)] = name;
                inserted = true;
            }
            sorted[it.key()] = *it;
        }
        if (!inserted) {
            sorted[std::to_string(id)] = name;
        }
        table = std::move(sorted);
    }

    const RefKind refKind = kind == NameKind::Variable ? RefKind::Variable : RefKind::Switch;
    const std::string oldMarkup = "{var:" + oldName + "}";
    const std::string newMarkup = "{var:" + (name.empty() ? std::to_string(id) : name) + "}";
    for (const std::string& file : files) {
        JsonDocument* document = project.edit(file);
        if (document == nullptr) {
            continue;
        }
        forEachRef(file, *document, [&](RefKind found, JsonDocument& value, const JsonPointer&) {
            if (found == refKind && value.is_string() && value.get<std::string>() == oldName) {
                value = name.empty() ? JsonDocument(id) : JsonDocument(name);
            }
        });
        if (kind == NameKind::Variable) {
            replaceInStrings(*document, oldMarkup, newMarkup);
        }
    }
    return true;
}

std::vector<std::string> stringTablePaths(EditorProject& project) {
    std::vector<std::string> paths;
    for (const std::string& path : project.jsonFiles()) {
        if (path.starts_with("data/strings/") && path.ends_with(".json")) {
            paths.push_back(path);
        }
    }
    return paths;
}

std::vector<DataSite> stringKeyUses(EditorProject& project, std::string_view key) {
    std::vector<DataSite> uses;
    const std::string value = std::string(data::kStringKeyPrefix) + std::string(key);
    const std::string markup = "{t:" + std::string(key) + "}";
    for (const std::string& path : project.jsonFiles()) {
        const JsonDocument* document = project.document(path);
        if (document == nullptr) {
            continue;
        }
        const bool table = path.starts_with("data/strings/");
        eachStringWhere(
            *document,
            [&](const std::string& text) {
                return (!table && text == value) || text.find(markup) != std::string::npos;
            },
            [&](const JsonPointer& at) { uses.push_back({path, at}); });
    }
    return uses;
}

bool engineTermKey(std::string_view key) {
    constexpr std::string_view kSpaces[] = {"battle.", "hint.", "menu.",  "options.", "save.",
                                            "shop.",   "term.", "title.", "param."};
    return std::any_of(std::begin(kSpaces), std::end(kSpaces),
                       [&](std::string_view space) { return key.starts_with(space); });
}

std::set<std::string, std::less<>> pluginStringKeys(EditorProject& project) {
    std::set<std::string, std::less<>> keys;
    std::error_code ec;
    const std::filesystem::path dir = core::fsPath(project.paths().resolve("plugins"));
    for (auto it = std::filesystem::recursive_directory_iterator(
             dir, std::filesystem::directory_options::skip_permission_denied, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file() || it->path().extension() != ".js") {
            continue;
        }
        const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(core::utf8Path(it->path()));
        if (!bytes) {
            continue;
        }
        const std::string text(bytes->begin(), bytes->end());
        for (std::size_t at = text.find(data::kStringKeyPrefix); at != std::string::npos;
             at = text.find(data::kStringKeyPrefix, at + 1)) {
            std::size_t end = at + data::kStringKeyPrefix.size();
            while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '.' ||
                                         text[end] == '-' || text[end] == '_')) {
                ++end;
            }
            if (end > at + data::kStringKeyPrefix.size()) {
                keys.insert(text.substr(at + data::kStringKeyPrefix.size(), end - at - data::kStringKeyPrefix.size()));
            }
        }
    }
    return keys;
}

bool validStringKey(std::string_view key) {
    return !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
               c == '_';
    });
}

bool renameStringKey(EditorProject& project, Transaction& edit, const std::string& from, const std::string& to,
                     std::string& error) {
    if (!validStringKey(to)) {
        error = core::msg("strings.keyChars", "ключ — латинские буквы, цифры, «.», «-» и «_»");
        return false;
    }
    if (from == to) {
        return true;
    }
    const std::vector<std::string> tables = stringTablePaths(project);
    for (const std::string& path : tables) {
        const JsonDocument* document = project.document(path);
        const JsonDocument* strings = document != nullptr ? fieldOf(*document, "strings") : nullptr;
        if (strings != nullptr && strings->is_object() && strings->contains(to)) {
            error = core::msg("strings.keyTaken", "ключ \"{0}\" уже есть в {1}", to, path);
            return false;
        }
    }
    std::set<std::string> files(tables.begin(), tables.end());
    for (const DataSite& use : stringKeyUses(project, from)) {
        files.insert(use.file);
    }
    for (const std::string& file : files) {
        edit.touch(file);
    }
    const std::string fromValue = std::string(data::kStringKeyPrefix) + from;
    const std::string toValue = std::string(data::kStringKeyPrefix) + to;
    for (const std::string& file : files) {
        JsonDocument* document = project.edit(file);
        if (document == nullptr) {
            continue;
        }
        const bool table = file.starts_with("data/strings/");
        if (table && document->contains("strings") && (*document)["strings"].is_object()) {
            // Ключ — на том же месте в таблице.
            JsonDocument& strings = (*document)["strings"];
            JsonDocument rebuilt = JsonDocument::object();
            for (auto it = strings.begin(); it != strings.end(); ++it) {
                rebuilt[it.key() == from ? to : it.key()] = *it;
            }
            strings = std::move(rebuilt);
        }
        if (!table) {
            // Значения "str:from" целиком.
            std::function<void(JsonDocument&)> replaceValues = [&](JsonDocument& value) {
                if (value.is_string() && value.get<std::string>() == fromValue) {
                    value = toValue;
                } else if (value.is_structured()) {
                    for (JsonDocument& child : value) {
                        replaceValues(child);
                    }
                }
            };
            replaceValues(*document);
        }
        replaceInStrings(*document, "{t:" + from + "}", "{t:" + to + "}");
    }
    return true;
}

} // namespace rccfrg::editor
