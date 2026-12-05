#include <rccfrg/core/resources.hpp>

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/platform.hpp>

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace rccfrg::core {

namespace {

constexpr std::size_t kMiB = std::size_t{1024} * 1024;

const std::string& emptyText() {
    static const std::string text;
    return text;
}

} // namespace

std::size_t defaultResourceBudget() noexcept {
    return Platform::isMobile() ? 64 * kMiB : 256 * kMiB;
}

// Слот реестра: ресурс или свободное место (live == false). Поколение растёт при выгрузке — старый хэндл не
// попадёт в новый ресурс того же слота.
struct Resources::Slot {
    bool live = false;
    std::uint32_t generation = 1;
    std::uint16_t type = 0;
    std::uint32_t variant = 0;
    std::string path;
    ResourceStatus status = ResourceStatus::Loading;
    std::string error;
    std::unique_ptr<detail::ResourceBox> box;
    std::uint64_t bytes = 0;
    std::uint32_t refs = 0;
    std::uint32_t version = 0;
    std::uint64_t lastUsed = 0; // часы реестра, когда отпустили последнюю ссылку
    std::optional<std::int64_t> modified; // время изменения файла при чтении
    bool watched = false; // в списке опроса
    std::uint32_t request = 0; // номер последнего запроса: результаты прежних не нужны
    Future<Done> pending; // чтение, разбор или сборка; удаление — отмена
    std::vector<std::function<void()>> waiters; // whenLoaded
};

// Опрос времени изменения файлов фоновым потоком (горячая перезагрузка, решение 6 плана M12).
struct Resources::Watcher {
    struct File {
        std::optional<std::int64_t> modified;
        int slots = 0;
    };

    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;
    std::chrono::milliseconds interval{1000};
    std::map<std::string, File, std::less<>> files;
    std::vector<std::string> changed;
    std::thread thread;

    void run() {
        const FileThreadScope fileThread; // fileModifiedTime идёт через SDL — поток не SDL
        setLogThreadName("watch");
        std::unique_lock lock(mutex);
        while (!stop) {
            wake.wait_for(lock, interval, [this] { return stop; });
            if (stop) {
                break;
            }
            std::vector<std::pair<std::string, std::optional<std::int64_t>>> known;
            known.reserve(files.size());
            for (const auto& [path, file] : files) {
                known.emplace_back(path, file.modified);
            }
            lock.unlock();
            std::vector<std::pair<std::string, std::optional<std::int64_t>>> found;
            for (const auto& [path, modified] : known) {
                if (std::optional<std::int64_t> now = fileModifiedTime(path); now != modified) {
                    found.emplace_back(path, now);
                }
            }
            lock.lock();
            for (auto& [path, now] : found) {
                // Главный поток мог тем временем перечитать файл и записать новое время — тогда изменения нет.
                const auto it = files.find(path);
                if (it != files.end() && it->second.modified != now) {
                    it->second.modified = now;
                    changed.push_back(std::move(path));
                }
            }
        }
    }
};

// --- ResourceRef --------------------------------------------------------------------------------

ResourceRef::ResourceRef(Resources* owner, std::uint32_t index) noexcept
    : m_owner(owner), m_index(index), m_generation(owner->m_slots[index]->generation) {
    owner->addRef(index);
}

ResourceRef::ResourceRef(const ResourceRef& other) noexcept
    : m_owner(other.m_owner), m_index(other.m_index), m_generation(other.m_generation) {
    if (m_owner != nullptr) {
        m_owner->addRef(m_index);
    }
}

ResourceRef::ResourceRef(ResourceRef&& other) noexcept
    : m_owner(std::exchange(other.m_owner, nullptr)), m_index(other.m_index), m_generation(other.m_generation) {}

ResourceRef& ResourceRef::operator=(const ResourceRef& other) noexcept {
    if (this != &other) {
        if (other.m_owner != nullptr) {
            other.m_owner->addRef(other.m_index);
        }
        reset();
        m_owner = other.m_owner;
        m_index = other.m_index;
        m_generation = other.m_generation;
    }
    return *this;
}

ResourceRef& ResourceRef::operator=(ResourceRef&& other) noexcept {
    if (this != &other) {
        reset();
        m_owner = std::exchange(other.m_owner, nullptr);
        m_index = other.m_index;
        m_generation = other.m_generation;
    }
    return *this;
}

ResourceRef::~ResourceRef() {
    reset();
}

void ResourceRef::reset() noexcept {
    if (m_owner != nullptr) {
        m_owner->release(m_index);
        m_owner = nullptr;
    }
}

ResourceStatus ResourceRef::status() const noexcept {
    const Resources::Slot* slot = m_owner != nullptr ? m_owner->slotOf(*this) : nullptr;
    return slot != nullptr ? slot->status : ResourceStatus::Failed;
}

const std::string& ResourceRef::error() const noexcept {
    const Resources::Slot* slot = m_owner != nullptr ? m_owner->slotOf(*this) : nullptr;
    return slot != nullptr && slot->status == ResourceStatus::Failed ? slot->error : emptyText();
}

const std::string& ResourceRef::path() const noexcept {
    const Resources::Slot* slot = m_owner != nullptr ? m_owner->slotOf(*this) : nullptr;
    return slot != nullptr ? slot->path : emptyText();
}

std::uint32_t ResourceRef::version() const noexcept {
    const Resources::Slot* slot = m_owner != nullptr ? m_owner->slotOf(*this) : nullptr;
    return slot != nullptr ? slot->version : 0;
}

const void* ResourceRef::object() const noexcept {
    const Resources::Slot* slot = m_owner != nullptr ? m_owner->slotOf(*this) : nullptr;
    return slot != nullptr && slot->status == ResourceStatus::Ready && slot->box ? slot->box->address() : nullptr;
}

// --- Resources ----------------------------------------------------------------------------------

Resources::Resources(std::size_t budget) : m_budget(budget) {}

Resources::~Resources() {
    setHotReload(false);
    // Сначала объекты: составной ресурс держит хэндлы других (лист — текстуру), они отпускаются здесь.
    for (const std::unique_ptr<Slot>& slot : m_slots) {
        if (!slot->live) {
            continue;
        }
        slot->pending = {};
        slot->waiters.clear();
        if (slot->box) {
            m_types[slot->type]->destroy(*slot->box);
            slot->box.reset();
        }
    }
    // Ссылки, что остались, — снаружи: хэндлы пережили реестр (ошибка программы).
    std::size_t held = 0;
    for (const std::unique_ptr<Slot>& slot : m_slots) {
        if (slot->live && slot->refs > 0) {
            ++held;
        }
    }
    if (held > 0) {
        RCCFRG_LOG_WARN("resources", "Реестр ресурсов удаляется, а ссылки на ресурсы остались: %zu", held);
    }
    m_destroying = true;
}

std::uint16_t Resources::addType(std::type_index type, std::unique_ptr<detail::ResourceTypeRecord> record) {
    if (const auto it = m_typeIds.find(type); it != m_typeIds.end()) {
        // Тип уже есть (модуль зарегистрировал его снова — новый рендерер в редакторе): загрузчик новый, ресурсы те же.
        m_types[it->second] = std::move(record);
        return it->second;
    }
    const auto id = static_cast<std::uint16_t>(m_types.size());
    m_types.push_back(std::move(record));
    m_typeIds.emplace(type, id);
    m_loads.push_back(0);
    m_reloads.push_back(0);
    return id;
}

const Resources::Slot* Resources::slotOf(const ResourceRef& ref) const noexcept {
    if (ref.m_index >= m_slots.size()) {
        return nullptr;
    }
    const Slot* slot = m_slots[ref.m_index].get();
    return slot->live && slot->generation == ref.m_generation ? slot : nullptr;
}

void Resources::addRef(std::uint32_t index) noexcept {
    if (m_destroying) {
        return;
    }
    Slot& slot = *m_slots[index];
    if (slot.refs++ == 0) {
        ++m_listChanges;
    }
}

void Resources::release(std::uint32_t index) noexcept {
    if (m_destroying) {
        return;
    }
    Slot& slot = *m_slots[index];
    if (slot.refs == 0) {
        return;
    }
    --slot.refs;
    if (slot.refs == 0) {
        slot.lastUsed = ++m_clock;
        ++m_listChanges;
    }
}

std::uint32_t Resources::acquireSlot(std::uint16_t type, std::string_view path, std::uint32_t variant, bool& created) {
    if (const auto it = m_index.find(KeyView{type, variant, path}); it != m_index.end()) {
        created = false;
        return it->second;
    }
    std::uint32_t index = 0;
    if (!m_free.empty()) {
        index = m_free.back();
        m_free.pop_back();
    } else {
        index = static_cast<std::uint32_t>(m_slots.size());
        m_slots.push_back(std::make_unique<Slot>());
    }
    Slot& slot = *m_slots[index];
    slot.live = true;
    slot.type = type;
    slot.variant = variant;
    slot.path = std::string(path);
    slot.status = ResourceStatus::Loading;
    m_index.emplace(Key{type, variant, slot.path}, index);
    ++m_listChanges;
    created = true;
    return index;
}

void Resources::startLoad(std::uint32_t index, ReadPriority priority) {
    Slot& slot = *m_slots[index];
    const std::uint32_t request = ++slot.request;
    const std::uint32_t generation = slot.generation;
    ResourceKey key{slot.path, slot.variant};
    auto decode = m_types[slot.type]->decode; // копия: работает в фоне, реестр мог бы её заменить
    std::string path = slot.path;
    slot.pending = readStampedFileAsync(std::move(path), priority)
                       .then([key = std::move(key), decode = std::move(decode)](Future<StampedBytes>& read) mutable {
                           if (read.failed()) {
                               return Future<DecodedFile>::failure(read.error());
                           }
                           return runInBackground(
                               [key = std::move(key), decode = std::move(decode), file = read.take()]() mutable {
                                   return DecodedFile{decode(std::move(file.bytes), key), file.modified};
                               });
                       })
                       .then([this, index, generation, request](Future<DecodedFile>& done) {
                           finishLoad(index, generation, request, done);
                       });
}

bool Resources::loadSync(std::uint32_t index) {
    Slot& slot = *m_slots[index];
    ++slot.request; // результат чтения в фоне (если оно идёт) уже не нужен
    slot.pending = {};
    const detail::ResourceTypeRecord& type = *m_types[slot.type];
    const ResourceKey key{slot.path, slot.variant};
    const std::optional<std::int64_t> modified = fileModifiedTime(key.path);
    std::string error;
    std::optional<Bytes> bytes = readFile(key.path, error);
    if (!bytes) {
        return installDecoded(index, nullptr, modified, key.path + ": " + error);
    }
    std::shared_ptr<void> decoded;
    try {
        decoded = type.decode(std::move(*bytes), key);
    } catch (const std::exception& e) {
        return installDecoded(index, nullptr, modified, e.what());
    }
    return installDecoded(index, decoded, modified, {});
}

void Resources::finishLoad(std::uint32_t index, std::uint32_t generation, std::uint32_t request,
                           Future<DecodedFile>& done) {
    if (index >= m_slots.size()) {
        return;
    }
    const Slot& slot = *m_slots[index];
    if (!slot.live || slot.generation != generation || slot.request != request) {
        return; // ресурс выгружен или запрошен заново
    }
    if (done.failed()) {
        installDecoded(index, nullptr, std::nullopt, done.error());
        return;
    }
    DecodedFile& file = done.get();
    installDecoded(index, file.decoded, file.modified, {});
}

bool Resources::installDecoded(std::uint32_t index, const std::shared_ptr<void>& decoded,
                               std::optional<std::int64_t> modified, std::string error) {
    Slot& slot = *m_slots[index];
    const detail::ResourceTypeRecord& type = *m_types[slot.type];
    const ResourceKey key{slot.path, slot.variant};
    std::unique_ptr<detail::ResourceBox> box;
    if (error.empty()) {
        try {
            if (slot.box && type.replace) {
                type.replace(*slot.box, decoded, key); // на месте: install без нового объекта
            } else {
                box = type.create(decoded, key);
            }
        } catch (const std::exception& e) {
            error = e.what();
        }
    }
    if (!error.empty()) {
        if (slot.box) {
            RCCFRG_LOG_WARN("resources", "Перезагрузка не удалась — остаётся прежний ресурс: %s", error.c_str());
            slot.modified = modified; // тот же файл не перечитывается снова, пока его не изменят ещё раз
            if (!type.composed && type.watch) {
                watchSlot(index, modified);
            }
        } else {
            fail(index, std::move(error));
        }
        return false;
    }
    install(index, std::move(box), modified);
    return true;
}

void Resources::install(std::uint32_t index, std::unique_ptr<detail::ResourceBox> box,
                        std::optional<std::int64_t> modified) {
    Slot& slot = *m_slots[index];
    const detail::ResourceTypeRecord& type = *m_types[slot.type];
    const bool replaced = slot.box != nullptr;
    if (replaced) {
        // Замена на месте: адрес объекта прежний — хэндлы и указатели get() остаются верными.
        if (box) {
            type.destroy(*slot.box);
            type.assign(*slot.box, *box);
            box.reset();
        }
        ++slot.version;
        ++m_reloads[slot.type];
    } else {
        slot.box = std::move(box);
        ++m_loads[slot.type];
    }
    const std::uint64_t bytes = type.memory(*slot.box);
    m_bytes = m_bytes - slot.bytes + bytes;
    slot.bytes = bytes;
    slot.status = ResourceStatus::Ready;
    slot.error.clear();
    slot.modified = modified;
    ++m_listChanges;
    if (!type.composed && type.watch) {
        watchSlot(index, modified);
    }
    if (replaced) {
        RCCFRG_LOG_INFO("resources", "Ресурс перезагружен: %s (%s, версия %u)", slot.path.c_str(), type.name.c_str(),
                        slot.version);
        notifyReload(index);
    }
    notifyWaiters(index);
}

void Resources::installNow(std::uint32_t index, std::unique_ptr<detail::ResourceBox> box) {
    Slot& slot = *m_slots[index];
    ++slot.request; // сборка в фоне (если идёт) уже не нужна
    slot.pending = {};
    install(index, std::move(box), std::nullopt);
}

void Resources::fail(std::uint32_t index, std::string error) {
    Slot& slot = *m_slots[index];
    slot.status = ResourceStatus::Failed;
    slot.error = std::move(error);
    ++m_listChanges;
    const detail::ResourceTypeRecord& type = *m_types[slot.type];
    if (!type.composed && type.watch) {
        // Файла нет или он с ошибкой: появится или исправится — перечитать.
        watchSlot(index, m_watcher ? fileModifiedTime(slot.path) : std::nullopt);
    }
    notifyWaiters(index);
}

void Resources::startCompose(std::uint32_t index, Future<std::unique_ptr<detail::ResourceBox>> build) {
    Slot& slot = *m_slots[index];
    const std::uint32_t request = ++slot.request;
    const std::uint32_t generation = slot.generation;
    slot.pending = build.then([this, index, generation, request](Future<std::unique_ptr<detail::ResourceBox>>& done) {
        if (index >= m_slots.size()) {
            return;
        }
        Slot& target = *m_slots[index];
        if (!target.live || target.generation != generation || target.request != request) {
            return;
        }
        if (done.failed()) {
            if (target.status == ResourceStatus::Ready) {
                RCCFRG_LOG_WARN("resources", "Пересборка %s не удалась — остаётся прежний: %s", target.path.c_str(),
                                done.error().c_str());
            } else {
                fail(index, done.error());
            }
            return;
        }
        install(index, done.take(), std::nullopt);
    });
}

void Resources::onSettled(std::uint32_t index, std::function<void()> callback) {
    Slot& slot = *m_slots[index];
    if (slot.status == ResourceStatus::Loading) {
        slot.waiters.push_back(std::move(callback));
    } else {
        callback();
    }
}

void Resources::notifyWaiters(std::uint32_t index) {
    std::vector<std::function<void()>> waiters = std::move(m_slots[index]->waiters);
    m_slots[index]->waiters.clear();
    for (std::function<void()>& waiter : waiters) {
        waiter();
    }
}

void Resources::notifyReload(std::uint32_t index) {
    if (m_listeners.empty()) {
        return;
    }
    const Slot& slot = *m_slots[index];
    const std::string path = slot.path; // слушатель может выгрузить ресурсы
    const ResourceReload reload{m_types[slot.type]->name, path, slot.variant, slot.version};
    const auto listeners = m_listeners; // слушатель может добавить или убрать слушателей
    for (const auto& [id, listener] : listeners) {
        listener(reload);
    }
}

void Resources::unload(std::uint32_t index) {
    Slot& slot = *m_slots[index];
    const detail::ResourceTypeRecord& type = *m_types[slot.type];
    RCCFRG_LOG_DEBUG("resources", "Выгружен: %s (%s)", slot.path.c_str(), type.name.c_str());
    slot.pending = {}; // чтение или сборка, если идут, отменяются
    if (slot.box) {
        type.destroy(*slot.box);
        slot.box.reset(); // объект может держать хэндлы других ресурсов (лист — текстуру)
    }
    m_bytes -= std::min(m_bytes, slot.bytes);
    if (slot.watched) {
        unwatchFile(slot.path);
    }
    if (const auto it = m_index.find(KeyView{slot.type, slot.variant, slot.path}); it != m_index.end()) {
        m_index.erase(it);
    }
    Slot& cleared = *m_slots[index]; // ссылка та же: слоты не двигаются (unique_ptr)
    cleared.live = false;
    ++cleared.generation;
    cleared.path.clear();
    cleared.error.clear();
    cleared.bytes = 0;
    cleared.refs = 0;
    cleared.version = 0;
    cleared.modified.reset();
    cleared.watched = false;
    cleared.waiters.clear();
    m_free.push_back(index);
    ++m_listChanges;
}

void Resources::update() {
    if (m_watcher) {
        std::vector<std::string> changed;
        {
            const std::lock_guard lock(m_watcher->mutex);
            changed.swap(m_watcher->changed);
        }
        for (const std::string& path : changed) {
            bool any = false;
            for (std::uint32_t index = 0; index < m_slots.size(); ++index) {
                Slot& slot = *m_slots[index];
                if (!slot.live || slot.path != path || slot.status == ResourceStatus::Loading ||
                    m_types[slot.type]->composed || !m_types[slot.type]->watch) {
                    continue;
                }
                any = true;
                startLoad(index, ReadPriority::Now);
            }
            if (any) {
                RCCFRG_LOG_INFO("resources", "Файл изменился: %s — перечитывается", path.c_str());
            }
        }
    }
    if (m_bytes <= m_budget) {
        return;
    }
    // Сверх бюджета — неиспользуемые, самые давние первыми.
    std::vector<std::uint32_t> unused;
    for (std::uint32_t index = 0; index < m_slots.size(); ++index) {
        const Slot& slot = *m_slots[index];
        // И без памяти: составной ресурс (лист персонажа) держит исходники, пока его не выгрузят.
        if (slot.live && slot.refs == 0 && slot.status != ResourceStatus::Loading) {
            unused.push_back(index);
        }
    }
    std::sort(unused.begin(), unused.end(),
              [this](std::uint32_t a, std::uint32_t b) { return m_slots[a]->lastUsed < m_slots[b]->lastUsed; });
    std::size_t evicted = 0;
    for (std::size_t i = 0; i < unused.size() && m_bytes > m_budget; ++i) {
        // Выгрузка составного ресурса отпускает его исходники — они могут стать неиспользуемыми (проверка — в
        // следующем update).
        if (m_slots[unused[i]]->live && m_slots[unused[i]]->refs == 0) {
            unload(unused[i]);
            ++evicted;
        }
    }
    if (evicted > 0) {
        RCCFRG_LOG_INFO("resources", "Сверх бюджета %zu МБ выгружено ресурсов: %zu", m_budget / kMiB, evicted);
    }
}

std::size_t Resources::collect(std::string_view type) {
    std::size_t removed = 0;
    // Составной ресурс держит исходники: после его выгрузки они могут стать неиспользуемыми — ещё круг.
    for (bool again = true; again;) {
        again = false;
        for (std::uint32_t index = 0; index < m_slots.size(); ++index) {
            const Slot& slot = *m_slots[index];
            if (slot.live && slot.refs == 0 && slot.status != ResourceStatus::Loading &&
                (type.empty() || m_types[slot.type]->name == type)) {
                unload(index);
                ++removed;
                again = true;
            }
        }
    }
    return removed;
}

std::size_t Resources::reloadChanged() {
    std::size_t reloaded = 0;
    for (std::uint32_t index = 0; index < m_slots.size(); ++index) {
        Slot& slot = *m_slots[index];
        if (!slot.live || m_types[slot.type]->composed) {
            continue;
        }
        if (slot.status == ResourceStatus::Failed) {
            if (slot.refs == 0) {
                unload(index); // ошибка забывается: следующий load попробует снова
            } else if (loadSync(index)) {
                ++reloaded;
            }
            continue;
        }
        // Грузится впервые — прочитает файл, какой он сейчас. Перезагрузка в фоне (опрос) — заменяется этой.
        if (slot.status == ResourceStatus::Loading) {
            continue;
        }
        if (fileModifiedTime(slot.path) != slot.modified) {
            RCCFRG_LOG_INFO("resources", "Файл изменился: %s — перечитывается", slot.path.c_str());
            if (loadSync(index)) {
                ++reloaded;
            }
        }
    }
    return reloaded;
}

void Resources::setHotReload(bool enabled, std::chrono::milliseconds interval) {
    if (Platform::isMobile()) {
        enabled = false; // на телефоне файлы игры не меняются (решение 6)
    }
    if (enabled == (m_watcher != nullptr)) {
        if (m_watcher) {
            const std::lock_guard lock(m_watcher->mutex);
            m_watcher->interval = interval;
        }
        return;
    }
    if (!enabled) {
        {
            const std::lock_guard lock(m_watcher->mutex);
            m_watcher->stop = true;
        }
        m_watcher->wake.notify_all();
        m_watcher->thread.join();
        m_watcher.reset();
        for (const std::unique_ptr<Slot>& slot : m_slots) {
            slot->watched = false;
        }
        return;
    }
    m_watcher = std::make_unique<Watcher>();
    m_watcher->interval = interval;
    for (const std::unique_ptr<Slot>& slot : m_slots) {
        const detail::ResourceTypeRecord& type = *m_types[slot->type];
        if (slot->live && !type.composed && type.watch && slot->status != ResourceStatus::Loading) {
            Watcher::File& file = m_watcher->files[slot->path];
            file.modified = slot->modified;
            ++file.slots;
            slot->watched = true;
        }
    }
    Watcher* watcher = m_watcher.get();
    m_watcher->thread = std::thread([watcher] { watcher->run(); });
}

bool Resources::hotReload() const noexcept {
    return m_watcher != nullptr;
}

void Resources::watchSlot(std::uint32_t index, std::optional<std::int64_t> modified) {
    if (!m_watcher) {
        return;
    }
    Slot& slot = *m_slots[index];
    const std::lock_guard lock(m_watcher->mutex);
    Watcher::File& file = m_watcher->files[slot.path];
    file.modified = modified;
    // Слот считается один раз: перезагрузка того же слота — только новое время.
    if (!slot.watched) {
        slot.watched = true;
        ++file.slots;
    }
}

void Resources::unwatchFile(const std::string& path) {
    if (!m_watcher) {
        return;
    }
    const std::lock_guard lock(m_watcher->mutex);
    const auto it = m_watcher->files.find(path);
    if (it != m_watcher->files.end() && --it->second.slots <= 0) {
        m_watcher->files.erase(it);
    }
}

int Resources::addReloadListener(std::function<void(const ResourceReload&)> listener) {
    const int id = m_nextListener++;
    m_listeners.emplace_back(id, std::move(listener));
    return id;
}

void Resources::removeReloadListener(int id) {
    std::erase_if(m_listeners, [id](const auto& entry) { return entry.first == id; });
}

ResourceStats Resources::stats() const {
    ResourceStats stats;
    stats.budget = m_budget;
    stats.bytes = m_bytes;
    stats.types.resize(m_types.size());
    for (std::size_t type = 0; type < m_types.size(); ++type) {
        stats.types[type].name = m_types[type]->name;
        stats.types[type].loads = m_loads[type];
        stats.types[type].reloads = m_reloads[type];
    }
    for (const std::unique_ptr<Slot>& slot : m_slots) {
        if (!slot->live) {
            continue;
        }
        ResourceTypeStats& type = stats.types[slot->type];
        ++type.count;
        ++stats.count;
        type.bytes += slot->bytes;
        if (slot->refs == 0) {
            ++type.unused;
            ++stats.unused;
        }
    }
    return stats;
}

std::vector<ResourceInfo> Resources::list() const {
    std::vector<ResourceInfo> result;
    for (const std::unique_ptr<Slot>& slot : m_slots) {
        if (slot->live) {
            result.push_back(
                {m_types[slot->type]->name, slot->path, slot->status, slot->refs, slot->bytes, slot->version});
        }
    }
    std::sort(result.begin(), result.end(), [](const ResourceInfo& a, const ResourceInfo& b) {
        return a.type != b.type ? a.type < b.type : a.path < b.path;
    });
    return result;
}

} // namespace rccfrg::core
