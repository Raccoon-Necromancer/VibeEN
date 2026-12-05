#include <rccfrg/editor/battle_documents.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/data/json_writer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

namespace rccfrg::editor {

namespace {

constexpr std::string_view kMemberOrder[] = {"enemy", "x", "y"};
constexpr std::string_view kCellOrder[] = {"cell", "x", "y", "scale", "opacity"};
constexpr std::string_view kEventOrder[] = {"frame", "type", "file", "volume", "pitch", "color", "steps", "power"};

JsonDocument* mutableField(JsonDocument& object, std::string_view key) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto it = object.find(std::string(key));
    return it != object.end() ? &*it : nullptr;
}

// Команды, у которых "enemy": N — номер врага группы.
bool enemyCommand(std::string_view id) {
    return id == "change-hp" || id == "change-state" || id == "enemy-escape";
}

int remapped(int index, const std::vector<int>& newIndex) {
    if (index < 0 || static_cast<std::size_t>(index) >= newIndex.size()) {
        return index;
    }
    return newIndex[static_cast<std::size_t>(index)];
}

// Обход ссылок на врагов в страницах группы: f(значение "enemy") для условий «HP врага» и команд.
template <typename Json, typename F> void eachEnemyRef(Json& value, bool commands, F&& f) {
    if (value.is_array()) {
        for (auto& item : value) {
            eachEnemyRef(item, commands, f);
        }
        return;
    }
    if (!value.is_object()) {
        return;
    }
    if (commands) {
        const auto cmd = value.find("cmd");
        if (cmd != value.end() && cmd->is_string() && enemyCommand(cmd->template get<std::string>())) {
            if (const auto enemy = value.find("enemy"); enemy != value.end() && enemy->is_number_integer()) {
                f(*enemy);
            }
        }
        for (auto it = value.begin(); it != value.end(); ++it) {
            if (it->is_structured()) {
                eachEnemyRef(*it, true, f);
            }
        }
        return;
    }
    // Страница: условие и команды.
    if (const auto conditions = value.find("conditions"); conditions != value.end() && conditions->is_object()) {
        if (const auto hp = conditions->find("enemyHp"); hp != conditions->end() && hp->is_object()) {
            if (const auto enemy = hp->find("enemy"); enemy != hp->end() && enemy->is_number_integer()) {
                f(*enemy);
            }
        }
    }
    if (const auto list = value.find("commands"); list != value.end()) {
        eachEnemyRef(*list, true, f);
    }
}

JsonDocument* membersOf(JsonDocument& troop) {
    JsonDocument* members = mutableField(troop, "members");
    return members != nullptr && members->is_array() ? members : nullptr;
}

// Где стоит враг index (как разбирает движок: без "x" — поровну по ширине).
double memberX(const JsonDocument& member, std::size_t index, std::size_t count) {
    if (const JsonDocument* x = fieldOf(member, "x"); x != nullptr && x->is_number()) {
        return x->get<double>();
    }
    return (static_cast<double>(index) + 0.5) / static_cast<double>(std::max<std::size_t>(1, count));
}

int intField(const JsonDocument& object, std::string_view key, int fallback) {
    const JsonDocument* value = fieldOf(object, key);
    return value != nullptr && value->is_number_integer() ? value->get<int>() : fallback;
}

// Номера кадров событий и удара — по функции map(старый номер) → новый.
void remapFrames(JsonDocument& animation, const std::function<int(int)>& map) {
    if (JsonDocument* events = mutableField(animation, "events"); events != nullptr && events->is_array()) {
        for (JsonDocument& event : *events) {
            if (!event.is_object()) {
                continue;
            }
            const int frame = intField(event, "frame", 0);
            const int moved = std::max(0, map(frame));
            if (moved != frame || event.contains("frame")) {
                if (moved == 0 && !event.contains("frame")) {
                    continue;
                }
                setOrdered(event, "frame", moved, kEventOrder);
            }
        }
    }
    if (JsonDocument* hit = mutableField(animation, "hit"); hit != nullptr && hit->is_number_integer()) {
        *hit = std::max(0, map(hit->get<int>()));
    }
}

} // namespace

void remapTroopEnemies(JsonDocument& troop, const std::vector<int>& newIndex) {
    JsonDocument* pages = mutableField(troop, "pages");
    if (pages == nullptr || !pages->is_array()) {
        return;
    }
    for (JsonDocument& page : *pages) {
        eachEnemyRef(page, false, [&](JsonDocument& enemy) { enemy = remapped(enemy.get<int>(), newIndex); });
    }
}

int troopEnemyRefs(const JsonDocument& troop, int index) {
    const JsonDocument* pages = fieldOf(troop, "pages");
    int count = 0;
    if (pages != nullptr && pages->is_array()) {
        for (const JsonDocument& page : *pages) {
            eachEnemyRef(page, false, [&](const JsonDocument& enemy) { count += enemy.get<int>() == index ? 1 : 0; });
        }
    }
    return count;
}

bool swapTroopMembers(JsonDocument& troop, std::size_t from, std::size_t to) {
    JsonDocument* members = membersOf(troop);
    if (members == nullptr || from >= members->size() || to >= members->size() || from == to) {
        return false;
    }
    // Без "x" место зависит от номера — сначала закрепить места, чтобы враги не прыгали.
    const std::size_t count = members->size();
    for (std::size_t i = 0; i < count; ++i) {
        JsonDocument& member = (*members)[i];
        if (member.is_object() && !member.contains("x")) {
            setOrdered(member, "x", roundFraction(memberX(member, i, count)), kMemberOrder);
        }
    }
    std::swap((*members)[from], (*members)[to]);
    std::vector<int> newIndex(count);
    for (std::size_t i = 0; i < count; ++i) {
        newIndex[i] = static_cast<int>(i);
    }
    newIndex[from] = static_cast<int>(to);
    newIndex[to] = static_cast<int>(from);
    remapTroopEnemies(troop, newIndex);
    return true;
}

bool removeTroopMember(JsonDocument& troop, std::size_t index) {
    JsonDocument* members = membersOf(troop);
    if (members == nullptr || index >= members->size() || members->size() <= 1) {
        return false;
    }
    const std::size_t count = members->size();
    std::vector<int> newIndex(count);
    for (std::size_t i = 0; i < count; ++i) {
        newIndex[i] = i < index ? static_cast<int>(i) : i == index ? -1 : static_cast<int>(i) - 1;
    }
    members->erase(index);
    remapTroopEnemies(troop, newIndex);
    return true;
}

int addTroopMember(JsonDocument& troop, int enemy) {
    if (!troop.is_object()) {
        return -1;
    }
    if (membersOf(troop) == nullptr) {
        troop["members"] = JsonDocument::array();
    }
    JsonDocument& members = *membersOf(troop);
    if (members.size() >= kMaxTroopMembers) {
        return -1;
    }
    // Места врагов без "x" зависят от их числа — закрепить их, чтобы новый враг никого не сдвинул.
    std::vector<double> taken;
    const std::size_t count = members.size();
    for (std::size_t i = 0; i < count; ++i) {
        JsonDocument& member = members[i];
        const double x = roundFraction(memberX(member, i, count));
        if (member.is_object() && !member.contains("x")) {
            setOrdered(member, "x", x, kMemberOrder);
        }
        taken.push_back(x);
    }
    // Свободное место: дальше всего от остальных (при равенстве — ближе к середине).
    double best = 0.5;
    double bestDistance = -1.0;
    for (int step = 10; step <= 90; ++step) {
        const double x = step / 100.0;
        double distance = 1.0;
        for (const double other : taken) {
            distance = std::min(distance, std::abs(other - x));
        }
        if (distance > bestDistance + 1e-9 ||
            (std::abs(distance - bestDistance) < 1e-9 && std::abs(x - 0.5) < std::abs(best - 0.5))) {
            best = x;
            bestDistance = distance;
        }
    }
    members.push_back(JsonDocument::object({{"enemy", enemy}, {"x", roundFraction(best)}}));
    return static_cast<int>(members.size()) - 1;
}

void spreadTroopMembers(JsonDocument& troop) {
    JsonDocument* members = membersOf(troop);
    if (members == nullptr) {
        return;
    }
    for (JsonDocument& member : *members) {
        if (member.is_object()) {
            member.erase("x");
        }
    }
}

double roundFraction(double value) {
    return std::clamp(std::round(value * 100.0) / 100.0, 0.0, 1.0);
}

JsonDocument newTroopPage() {
    return JsonDocument::object({{"conditions", JsonDocument::object({{"turn", JsonDocument::object({{"a", 1}})}})},
                                 {"commands", JsonDocument::array()}});
}

JsonDocument frameCells(const JsonDocument& frame) {
    JsonDocument cells = JsonDocument::array();
    const auto full = [](const JsonDocument& value) {
        JsonDocument cell = JsonDocument::object();
        if (value.is_number_integer()) {
            cell["cell"] = value.get<int>();
        } else {
            cell["cell"] = intField(value, "cell", 0);
        }
        cell["x"] = value.is_object() ? intField(value, "x", 0) : 0;
        cell["y"] = value.is_object() ? intField(value, "y", 0) : 0;
        cell["scale"] = value.is_object() ? intField(value, "scale", 100) : 100;
        cell["opacity"] = value.is_object() ? intField(value, "opacity", 255) : 255;
        return cell;
    };
    if (frame.is_number_integer()) {
        if (frame.get<int>() >= 0) {
            cells.push_back(full(frame));
        }
        return cells;
    }
    if (frame.is_array()) {
        for (const JsonDocument& value : frame) {
            if (value.is_number_integer() || value.is_object()) {
                cells.push_back(full(value));
            }
        }
    }
    return cells;
}

JsonDocument compactFrame(const JsonDocument& cells) {
    if (!cells.is_array() || cells.empty()) {
        return -1;
    }
    const auto plain = [](const JsonDocument& cell) {
        return intField(cell, "x", 0) == 0 && intField(cell, "y", 0) == 0 && intField(cell, "scale", 100) == 100 &&
               intField(cell, "opacity", 255) == 255;
    };
    if (cells.size() == 1 && plain(cells.front())) {
        return intField(cells.front(), "cell", 0);
    }
    JsonDocument frame = JsonDocument::array();
    for (const JsonDocument& cell : cells) {
        JsonDocument written = JsonDocument::object({{"cell", intField(cell, "cell", 0)}});
        const auto keep = [&](std::string_view key, int fallback) {
            const int value = intField(cell, key, fallback);
            if (value != fallback) {
                setOrdered(written, key, value, kCellOrder);
            }
        };
        keep("x", 0);
        keep("y", 0);
        keep("scale", 100);
        keep("opacity", 255);
        frame.push_back(std::move(written));
    }
    return frame;
}

void insertAnimationFrame(JsonDocument& animation, std::size_t at, JsonDocument frame) {
    if (!animation.is_object()) {
        return;
    }
    JsonDocument* frames = mutableField(animation, "frames");
    if (frames == nullptr || !frames->is_array()) {
        animation["frames"] = JsonDocument::array();
        frames = mutableField(animation, "frames");
    }
    at = std::min(at, frames->size());
    frames->insert(frames->begin() + static_cast<std::ptrdiff_t>(at), std::move(frame));
    const int position = static_cast<int>(at);
    remapFrames(animation, [position](int f) { return f >= position ? f + 1 : f; });
}

bool removeAnimationFrame(JsonDocument& animation, std::size_t at) {
    JsonDocument* frames = mutableField(animation, "frames");
    if (frames == nullptr || !frames->is_array() || at >= frames->size() || frames->size() <= 1) {
        return false;
    }
    frames->erase(at);
    const int position = static_cast<int>(at);
    const int size = static_cast<int>(frames->size());
    remapFrames(animation, [position, size](int f) {
        if (f > position) {
            return f - 1;
        }
        return f == position && position >= size ? size - 1 : f;
    });
    return true;
}

bool moveAnimationFrame(JsonDocument& animation, std::size_t from, std::size_t to) {
    JsonDocument* frames = mutableField(animation, "frames");
    if (frames == nullptr || !frames->is_array() || from >= frames->size() || to >= frames->size() || from == to) {
        return false;
    }
    JsonDocument frame = (*frames)[from];
    frames->erase(from);
    frames->insert(frames->begin() + static_cast<std::ptrdiff_t>(to), std::move(frame));
    const int a = static_cast<int>(from);
    const int b = static_cast<int>(to);
    remapFrames(animation, [a, b](int f) {
        if (f == a) {
            return b;
        }
        if (a < b && f > a && f <= b) {
            return f - 1;
        }
        if (b < a && f >= b && f < a) {
            return f + 1;
        }
        return f;
    });
    return true;
}

std::optional<data::AnimationDef> parseAnimationRecord(const JsonDocument& record, std::string& error) {
    JsonDocument document = JsonDocument::object();
    document["format"] = "rccfrg.animations";
    document["version"] = 1;
    document["animations"] = JsonDocument::array({record});
    const std::string text = data::writeJson(document, data::JsonStyle::Compact);
    data::LoadResult<std::vector<data::AnimationDef>> result =
        data::parseAnimations({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, "animations.json");
    if (!result.ok() || result.value->empty()) {
        error = result.ok() ? std::string(core::msg("editor.noRecord", "нет записи")) : result.error;
        return std::nullopt;
    }
    error.clear();
    return std::move(result.value->front());
}

std::string colorText(data::Rgba8 color) {
    char text[16];
    if (color.a == 255) {
        std::snprintf(text, sizeof text, "#%02x%02x%02x", color.r, color.g, color.b);
    } else {
        std::snprintf(text, sizeof text, "#%02x%02x%02x%02x", color.r, color.g, color.b, color.a);
    }
    return text;
}

} // namespace rccfrg::editor
