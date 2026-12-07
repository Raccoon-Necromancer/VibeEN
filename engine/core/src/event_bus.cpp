#include <rccfrg/core/event_bus.hpp>

#include <rccfrg/core/jobs.hpp>
#include <rccfrg/core/log.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace rccfrg::core {

// --- подписка --------------------------------------------------------------------------------------------------------

Subscription& Subscription::operator=(Subscription&& other) noexcept {
    if (this != &other) {
        reset();
        m_bus = other.m_bus;
        m_id = other.m_id;
        other.m_bus = nullptr;
    }
    return *this;
}

void Subscription::reset() noexcept {
    if (m_bus != nullptr) {
        m_bus->unsubscribe(m_id);
        m_bus = nullptr;
    }
}

// --- событие текстом -------------------------------------------------------------------------------------------------

namespace {

// Дописать в буфер (обрезка — по размеру); pos — сколько уже записано.
void append(char* buffer, std::size_t size, std::size_t& pos, const char* text, std::size_t length) noexcept {
    if (pos + 1 >= size) {
        return;
    }
    const std::size_t room = size - 1 - pos;
    const std::size_t count = std::min(room, length);
    std::copy_n(text, count, buffer + pos);
    pos += count;
    buffer[pos] = '\0';
}

void append(char* buffer, std::size_t size, std::size_t& pos, std::string_view text) noexcept {
    append(buffer, size, pos, text.data(), text.size());
}

void appendFields(const TypeInfo& type, const void* object, char* buffer, std::size_t size, std::size_t& pos,
                  int depth) noexcept {
    append(buffer, size, pos, "{");
    bool first = true;
    for (const FieldInfo& field : type.fields) {
        if (field.attributes.hidden) {
            continue;
        }
        append(buffer, size, pos, first ? "" : ", ");
        first = false;
        append(buffer, size, pos, field.publicName());
        append(buffer, size, pos, ": ");
        if (field.get != nullptr) {
            const Value value = field.get(object);
            const bool text = std::holds_alternative<std::string>(value) && field.kind == ValueKind::String;
            if (text) {
                append(buffer, size, pos, "\"");
            }
            if (pos + 1 < size) {
                pos += formatValue(value, buffer + pos, size - pos);
            }
            if (text) {
                append(buffer, size, pos, "\"");
            }
        } else if (field.nested != nullptr && field.type != nullptr && depth < 2) {
            appendFields(*field.type, field.nested(object), buffer, size, pos, depth + 1);
        } else {
            append(buffer, size, pos, "…");
        }
    }
    append(buffer, size, pos, "}");
}

} // namespace

std::size_t describeEvent(const TypeInfo& type, const void* event, char* buffer, std::size_t size) noexcept {
    if (size == 0) {
        return 0;
    }
    buffer[0] = '\0';
    std::size_t pos = 0;
    if (!type.attributes.name.empty()) {
        append(buffer, size, pos, type.attributes.name);
    } else if (!type.name.empty()) {
        const char first = static_cast<char>(std::tolower(static_cast<unsigned char>(type.name[0])));
        append(buffer, size, pos, &first, 1);
        append(buffer, size, pos, type.name.substr(1));
    }
    append(buffer, size, pos, " ");
    appendFields(type, event, buffer, size, pos, 0);
    return pos;
}

std::string describeEvent(const TypeInfo& type, const void* event) {
    char buffer[512];
    const std::size_t length = describeEvent(type, event, buffer, sizeof(buffer));
    return {buffer, length};
}

// --- шина ------------------------------------------------------------------------------------------------------------

EventBus::~EventBus() {
    const std::scoped_lock lock(m_queueMutex);
    for (const Queued& item : m_queue) {
        item.destroy(item.event);
    }
}

Subscription EventBus::subscribe(const TypeInfo& type, Handler handler) {
    assertMainThread();
    const std::uint64_t id = m_nextId++;
    m_owners.emplace(id, &type);
    if (m_depth > 0) {
        m_pending.emplace_back(&type, Entry{id, std::move(handler), false});
    } else {
        m_handlers[&type].push_back({id, std::move(handler), false});
    }
    return {this, id};
}

void EventBus::unsubscribe(std::uint64_t id) noexcept {
    const auto owner = m_owners.find(id);
    if (owner == m_owners.end()) {
        return;
    }
    const TypeInfo* type = owner->second;
    m_owners.erase(owner);
    for (auto& [pendingType, entry] : m_pending) {
        if (entry.id == id) {
            entry.removed = true;
            return;
        }
    }
    const auto list = m_handlers.find(type);
    if (list == m_handlers.end()) {
        return;
    }
    const auto it =
        std::find_if(list->second.begin(), list->second.end(), [id](const Entry& entry) { return entry.id == id; });
    if (it == list->second.end()) {
        return;
    }
    if (m_depth > 0) {
        it->removed = true; // рассылка идёт по списку: удалить — после неё (settle)
        m_dirty = true;
    } else {
        list->second.erase(it);
    }
}

void EventBus::settle() {
    if (m_dirty) {
        for (auto& [type, list] : m_handlers) {
            std::erase_if(list, [](const Entry& entry) { return entry.removed; });
        }
        m_dirty = false;
    }
    if (!m_pending.empty()) {
        for (auto& [type, entry] : m_pending) {
            if (!entry.removed) {
                m_handlers[type].push_back(std::move(entry));
            }
        }
        m_pending.clear();
    }
}

void EventBus::publish(const TypeInfo& type, const void* event) {
    assertMainThread();
    if (m_depth >= kMaxDepth) {
        char text[kRecentLength];
        describeEvent(type, event, text, sizeof(text));
        RCCFRG_LOG_ERROR("events", "Публикации вложены глубже %d уровней — событие не разослано: %s", kMaxDepth, text);
        return;
    }
    ++m_published;
    if (!type.attributes.quiet) {
        record(type, event);
    }
    const auto found = m_handlers.find(&type);
    if (found == m_handlers.end() || found->second.empty()) {
        return;
    }
    // Список не растёт и не сжимается во время рассылки (подписки — в m_pending, отписки — пометкой): ссылки верны.
    struct Depth {
        EventBus& bus;
        explicit Depth(EventBus& owner) : bus(owner) { ++bus.m_depth; }
        ~Depth() {
            if (--bus.m_depth == 0) {
                bus.settle();
            }
        }
        Depth(const Depth&) = delete;
        Depth& operator=(const Depth&) = delete;
    } depth(*this);
    std::vector<Entry>& list = found->second;
    const std::size_t count = list.size();
    for (std::size_t i = 0; i < count; ++i) {
        if (!list[i].removed) {
            list[i].handler(event);
        }
    }
}

void EventBus::record(const TypeInfo& type, const void* event) {
    std::array<char, kRecentLength>& slot = m_recent[m_recentNext];
    describeEvent(type, event, slot.data(), slot.size());
    m_recentNext = (m_recentNext + 1) % kRecentCount;
    m_recentCount = std::min(m_recentCount + 1, kRecentCount);
    if (logLevel() <= LogLevel::Debug) {
        RCCFRG_LOG_DEBUG("events", "%s", slot.data());
    }
}

void EventBus::enqueueErased(const TypeInfo& type, void* event, void (*destroy)(void*)) {
    const std::scoped_lock lock(m_queueMutex);
    m_queue.push_back({&type, event, destroy});
}

void EventBus::dispatchQueued() {
    assertMainThread();
    {
        const std::scoped_lock lock(m_queueMutex);
        if (m_queue.empty()) {
            return;
        }
        std::swap(m_queue, m_dispatching);
    }
    // Обработчик, бросивший исключение, не оставляет событий неудалёнными.
    struct Cleanup {
        std::vector<Queued>& items;
        std::size_t next = 0;
        ~Cleanup() {
            for (std::size_t i = next; i < items.size(); ++i) {
                items[i].destroy(items[i].event);
            }
            items.clear();
        }
    } cleanup{m_dispatching};
    for (; cleanup.next < m_dispatching.size(); ++cleanup.next) {
        const Queued item = m_dispatching[cleanup.next];
        m_dispatching[cleanup.next].destroy = [](void*) {};
        publish(*item.type, item.event);
        item.destroy(item.event);
    }
}

std::size_t EventBus::queued() const {
    const std::scoped_lock lock(m_queueMutex);
    return m_queue.size();
}

void EventBus::registerEvent(const TypeInfo& type) {
    if (std::find(m_events.begin(), m_events.end(), &type) == m_events.end()) {
        m_events.push_back(&type);
    }
}

const TypeInfo* EventBus::findEvent(std::string_view name) const noexcept {
    for (const TypeInfo* type : m_events) {
        const bool named = !type->attributes.name.empty();
        if (named ? type->attributes.name == name
                  : type->name.size() == name.size() && !name.empty() &&
                        std::tolower(static_cast<unsigned char>(type->name[0])) == name[0] &&
                        type->name.substr(1) == name.substr(1)) {
            return type;
        }
    }
    return nullptr;
}

std::vector<std::string> EventBus::recentEvents() const {
    std::vector<std::string> result;
    result.reserve(m_recentCount);
    for (std::size_t i = 0; i < m_recentCount; ++i) {
        const std::size_t index = (m_recentNext + kRecentCount - 1 - i) % kRecentCount;
        result.emplace_back(m_recent[index].data());
    }
    return result;
}

bool EventBus::hasSubscribers(const TypeInfo& type) const noexcept {
    const auto found = m_handlers.find(&type);
    return found != m_handlers.end() && !found->second.empty();
}

std::size_t EventBus::subscriptionCount() const noexcept {
    return m_owners.size();
}

EventBus& events() {
    static EventBus bus;
    return bus;
}

} // namespace rccfrg::core
