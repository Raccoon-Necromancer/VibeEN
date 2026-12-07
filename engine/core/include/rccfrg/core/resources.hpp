#pragma once

// Реестр ресурсов (шаг M12c, решения 5 и 6 плана M12): текстуры, звуки, скрипты и данные живут в одном месте.
//
//   core::Handle<render::Texture> hero = resources.load<render::Texture>("project://assets/characters/hero.png");
//   if (const render::Texture* texture = hero.get()) { … } // готово; пока грузится — nullptr
//
// Файл грузится один раз: второй load того же пути (того же типа и варианта) даёт тот же ресурс. Хэндл — номер
// слота и поколение, каждая копия хэндла — ссылка. Ресурс без ссылок не удаляется сразу: он ждёт среди
// неиспользуемых, пока память укладывается в бюджет (на телефоне 64 МБ, на компьютере 256 МБ), — возврат на
// прежнюю карту не читает диск снова. Лишние выгружает update между кадрами, самые давние первыми; collect —
// все неиспользуемые сразу.
//
// Тип ресурса регистрирует модуль — ядро форматов не знает: Рендер — текстуры, Аудио — звуки, Логика — скрипты
// и карты. Загрузчик (ResourceLoader) проходит стадии: чтение (поток ввода-вывода, M12b) → разбор (decode, фоновый
// поток, только над байтами) → создание (create, главный поток: например, текстура в GPU) → удаление (destroy,
// главный поток). Составной ресурс (лист персонажа, атлас тайлов карты) модуль собирает из других ресурсов сам и
// отдаёт реестру обещанием (compose): дальше он живёт и выгружается как файловый.
//
// Горячая перезагрузка (решение 6): на компьютере фоновый поток раз в секунду опрашивает время изменения
// загруженных файлов (setHotReload). Изменённый файл перечитывается, новый объект встаёт в тот же слот на место
// прежнего: хэндлы и указатели get() остаются верными, у ресурса растёт версия (version), слушатели перезагрузки
// узнают путь. Не удалось — остаётся прежний объект, причина — в лог.
//
// Реестр, хэндлы и get() — только в главном потоке. Реестр живёт дольше всех хэндлов. Указатель get() верен, пока
// жив ресурс: у хэндла — всегда, без хэндла — до следующего update.

#include <rccfrg/core/async.hpp>
#include <rccfrg/core/pool.hpp>
#include <rccfrg/core/reflect.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeindex>
#include <utility>
#include <vector>

namespace rccfrg::core {

class Resources;

enum class ResourceStatus : std::uint8_t {
    Loading, // читается, разбирается или собирается
    Ready,
    Failed, // ошибка — в error()
};

// Что грузится: путь (виртуальный или диска; у составного ресурса — имя) и вариант — число, которое загрузчик
// понимает сам (фильтр текстуры). Один путь с разными вариантами — разные ресурсы.
struct ResourceKey {
    std::string path;
    std::uint32_t variant = 0;
};

// Бюджет памяти неиспользуемых ресурсов по умолчанию: 64 МБ на телефоне, 256 МБ на компьютере.
[[nodiscard]] std::size_t defaultResourceBudget() noexcept;

// Файловый тип ресурса: T — объект в реестре, Decoded — результат разбора в фоне (по умолчанию тот же T).
template <typename T, typename Decoded = T> struct ResourceLoader {
    std::string name; // ключ типа в статистике и сводке профайлера ("texture", "sound")
    // Фоновый поток: байты файла → разобранное. Только над байтами и key (без игрового состояния). Ошибка —
    // исключение (текст — what(), с путём).
    std::function<Decoded(Bytes&& bytes, const ResourceKey& key)> decode;
    // Главный поток: разобранное → объект (текстура в GPU). Пусто — объект и есть разобранное (T == Decoded).
    // Ошибка — исключение.
    std::function<T(Decoded&& decoded, const ResourceKey& key)> create;
    std::function<void(T& object)> destroy; // главный поток; пусто — объект удаляется сам
    std::function<std::size_t(const T& object)> memory; // байт; пусто — 0
    // Главный поток, перезагрузка: разобранное — в прежний объект на месте (текстура: новое изображение под тем же
    // номером — меши и копии render::Texture остаются верными). Пусто — create нового объекта и destroy прежнего.
    // Ошибка — исключение (остаётся прежний объект).
    std::function<void(T& object, Decoded&& decoded, const ResourceKey& key)> replace;
    // Горячая перезагрузка файлов этого типа. Данные, которые перечитываются целиком по команде редактора
    // (карта, исходник плагина), — false.
    bool watch = true;
};

// Составной тип: объект собирает модуль (compose), реестр его хранит, считает и выгружает.
template <typename T> struct ComposedType {
    std::string name;
    std::function<void(T& object)> destroy;
    std::function<std::size_t(const T& object)> memory;
};

// Статистика (строка «Ресурсы» на F3, сводка профайлера).
struct ResourceTypeStats {
    std::string name;
    std::size_t count = 0; // ресурсов в реестре
    std::size_t unused = 0; // из них без ссылок
    std::uint64_t bytes = 0;
    std::uint64_t loads = 0; // загрузок с запуска (файл прочитан и разобран; у составного — собран)
    std::uint64_t reloads = 0; // перезагрузок с запуска
};

struct ResourceStats {
    std::size_t count = 0;
    std::size_t unused = 0;
    std::uint64_t bytes = 0;
    std::uint64_t budget = 0;
    std::vector<ResourceTypeStats> types; // в порядке регистрации

    [[nodiscard]] const ResourceTypeStats* type(std::string_view name) const noexcept {
        for (const ResourceTypeStats& entry : types) {
            if (entry.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }
};

// Ресурс в списке (профайлер редактора).
struct ResourceInfo {
    std::string type;
    std::string path;
    ResourceStatus status = ResourceStatus::Loading;
    std::uint32_t refs = 0;
    std::uint64_t bytes = 0;
    std::uint32_t version = 0;

    friend bool operator==(const ResourceInfo&, const ResourceInfo&) = default;
};

// Ресурс перезагружен или пересобран — событие шины (core::events(), шаг M12e; главный поток, после замены объекта).
// registry — Resources::id() реестра: у редактора и плеера свои реестры.
struct ResourceReloaded {
    std::string type;
    std::string path;
    std::uint32_t variant = 0;
    std::uint32_t version = 0;
    std::uint64_t registry = 0;
};
RCCFRG_REFLECT(ResourceReloaded, core::since(3), core::hint("файл ресурса изменился на диске и перечитан"),
               RCCFRG_FIELD(type), RCCFRG_FIELD(path), RCCFRG_FIELD(variant, core::hidden()), RCCFRG_FIELD(version),
               RCCFRG_FIELD(registry, core::hidden()))

namespace detail {

// Объект ресурса в слоте: адрес не меняется до выгрузки, перезагрузка заменяет значение на месте.
class ResourceBox {
public:
    ResourceBox() = default;
    ResourceBox(const ResourceBox&) = delete;
    ResourceBox& operator=(const ResourceBox&) = delete;
    virtual ~ResourceBox() = default;
    [[nodiscard]] virtual const void* address() const noexcept = 0;
};

template <typename T> class TypedBox final : public ResourceBox {
public:
    explicit TypedBox(T object) : value(std::move(object)) {}
    [[nodiscard]] const void* address() const noexcept override { return &value; }
    T value;
};

// Тип с ролями без шаблона (реестр хранит слоты всех типов вместе).
struct ResourceTypeRecord {
    std::string name;
    bool composed = false;
    bool watch = false;
    // Фон: байты → разобранное (std::shared_ptr<void> держит Decoded).
    std::function<std::shared_ptr<void>(Bytes&&, const ResourceKey&)> decode;
    // Главный поток: разобранное → объект.
    std::function<std::unique_ptr<ResourceBox>(const std::shared_ptr<void>&, const ResourceKey&)> create;
    // Значение fresh — в box (прежнее удалено destroy заранее).
    std::function<void(ResourceBox& box, ResourceBox& fresh)> assign;
    // Перезагрузка на месте (ResourceLoader::replace); пусто — create, destroy и assign.
    std::function<void(ResourceBox& box, const std::shared_ptr<void>&, const ResourceKey&)> replace;
    std::function<void(ResourceBox& box)> destroy;
    std::function<std::size_t(const ResourceBox& box)> memory;
};

} // namespace detail

// Ссылка на ресурс любого типа (копия — ещё одна ссылка). Пустая — valid() ложно.
class ResourceRef {
public:
    ResourceRef() noexcept = default;
    ResourceRef(const ResourceRef& other) noexcept;
    ResourceRef(ResourceRef&& other) noexcept;
    ResourceRef& operator=(const ResourceRef& other) noexcept;
    ResourceRef& operator=(ResourceRef&& other) noexcept;
    ~ResourceRef();

    [[nodiscard]] bool valid() const noexcept { return m_owner != nullptr; }
    [[nodiscard]] ResourceStatus status() const noexcept;
    [[nodiscard]] bool ready() const noexcept { return valid() && status() == ResourceStatus::Ready; }
    [[nodiscard]] bool failed() const noexcept { return valid() && status() == ResourceStatus::Failed; }
    [[nodiscard]] bool loading() const noexcept { return valid() && status() == ResourceStatus::Loading; }
    // Текст ошибки (failed()); иначе пусто.
    [[nodiscard]] const std::string& error() const noexcept;
    // Путь (или имя составного ресурса).
    [[nodiscard]] const std::string& path() const noexcept;
    // 0 — первая загрузка; +1 на каждую перезагрузку и пересборку.
    [[nodiscard]] std::uint32_t version() const noexcept;
    // Отпустить ссылку.
    void reset() noexcept;

    friend bool operator==(const ResourceRef& a, const ResourceRef& b) noexcept {
        return a.m_owner == b.m_owner && a.m_key == b.m_key;
    }

protected:
    friend class Resources;
    // Новая ссылка на ресурс key реестра owner.
    ResourceRef(Resources* owner, SlotKey key) noexcept;
    [[nodiscard]] const void* object() const noexcept;

private:
    Resources* m_owner = nullptr;
    SlotKey m_key;
};

template <typename T> class Handle : public ResourceRef {
public:
    Handle() noexcept = default;

    // Объект; пока грузится или с ошибкой — nullptr.
    [[nodiscard]] const T* get() const noexcept { return static_cast<const T*>(object()); }
    [[nodiscard]] const T& operator*() const noexcept { return *get(); }
    [[nodiscard]] const T* operator->() const noexcept { return get(); }

private:
    friend class Resources;
    Handle(Resources* owner, SlotKey key) noexcept : ResourceRef(owner, key) {}
};

class Resources {
public:
    explicit Resources(std::size_t budget = defaultResourceBudget());
    Resources(const Resources&) = delete;
    Resources& operator=(const Resources&) = delete;
    // Удаляет все объекты (destroy) и останавливает опрос файлов. Хэндлов к этому времени быть не должно (те, что
    // остались, — в лог).
    ~Resources();

    // --- типы ------------------------------------------------------------------------------------
    template <typename T, typename Decoded> void registerType(ResourceLoader<T, Decoded> loader);
    template <typename T> void registerType(ComposedType<T> type);
    template <typename T> [[nodiscard]] bool hasType() const noexcept {
        return m_typeIds.contains(std::type_index(typeid(T)));
    }

    // --- загрузка --------------------------------------------------------------------------------
    // Файл: возвращается сразу. Уже в реестре — тот же ресурс (готовый, грузится или с ошибкой: ошибка помнится до
    // collect или reloadChanged); нет — чтение и разбор идут в фоне. Тип T должен быть зарегистрирован.
    template <typename T>
    [[nodiscard]] Handle<T> load(std::string_view path, std::uint32_t variant = 0,
                                 ReadPriority priority = ReadPriority::Now);
    // То же, но сразу: если ресурс не готов, файл читается, разбирается и создаётся здесь же, в главном потоке
    // (картинки окон, звуки, исходники плагинов при запуске — маленькие файлы, нужные в этом кадре).
    template <typename T> [[nodiscard]] Handle<T> loadNow(std::string_view path, std::uint32_t variant = 0);
    // Ресурс в реестре (любой статус); нет — пустой хэндл. Не грузит.
    template <typename T> [[nodiscard]] Handle<T> find(std::string_view path, std::uint32_t variant = 0);
    // Составной ресурс по имени: есть — он; нет — build() собирает его (обещание объекта, ошибка — ошибка ресурса).
    // Сборку держит реестр: её не отменяет то, что хэндлы отпустили.
    template <typename T>
    [[nodiscard]] Handle<T> compose(std::string_view name, const std::function<Future<T>()>& build,
                                    std::uint32_t variant = 0);
    // То же сразу: нет готового — buildNow() собирает его здесь же, в главном потоке (исключение — ошибка ресурса).
    template <typename T>
    [[nodiscard]] Handle<T> composeNow(std::string_view name, const std::function<T()>& buildNow,
                                       std::uint32_t variant = 0);
    // Пересобрать готовый составной ресурс (его исходники изменились): новый объект встаёт на место прежнего, как
    // при перезагрузке файла. Ошибка — остаётся прежний, причина — в лог.
    template <typename T> void recompose(const Handle<T>& handle, Future<T> rebuilt);
    // Обещание: ресурс готов (значение — хэндл) или ошибка (текст ресурса). Удобно собирать группы (whenAll).
    template <typename T> [[nodiscard]] Future<Handle<T>> whenLoaded(const Handle<T>& handle);

    // --- между кадрами ---------------------------------------------------------------------------
    // Раз в кадр, в главном потоке, когда на прежние объекты уже никто не ссылается (в начале кадра после
    // pumpCompletions): изменённые на диске файлы (опрос) — перечитать; неиспользуемые сверх бюджета — выгрузить.
    void update();
    // Выгрузить все неиспользуемые ресурсы (и запомненные ошибки) сейчас; type — только ресурсы типа с этим именем
    // ("atlas"). Сколько выгружено.
    std::size_t collect(std::string_view type = {});
    // Сравнить время изменения всех загруженных файлов (и тех типов, что не опрашиваются) с прочитанным и перечитать
    // изменённые; запомненные ошибки забыть. Сразу, в главном потоке, без опроса (команда перезагрузки: после неё
    // load и loadNow дают новые объекты). Сколько перечитано.
    std::size_t reloadChanged();

    void setBudget(std::size_t bytes) noexcept { m_budget = bytes; }
    [[nodiscard]] std::size_t budget() const noexcept { return m_budget; }
    // Опрос времени изменения загруженных файлов фоновым потоком раз в interval (горячая перезагрузка).
    void setHotReload(bool enabled, std::chrono::milliseconds interval = std::chrono::seconds(1));
    [[nodiscard]] bool hotReload() const noexcept;

    // Номер реестра в событии ResourceReloaded: перезагрузку и пересборку ресурса реестр публикует на шине
    // (core::events()), подписчик сверяет номер со своим реестром.
    [[nodiscard]] std::uint64_t id() const noexcept { return m_id; }

    // --- показ -----------------------------------------------------------------------------------
    [[nodiscard]] ResourceStats stats() const;
    // Все ресурсы: по типу, затем по пути.
    [[nodiscard]] std::vector<ResourceInfo> list() const;
    // Растёт при каждом изменении списка (ресурс добавлен, выгружен, готов, перезагружен, число ссылок стало или
    // перестало быть нулём) — список стоит отправлять заново.
    [[nodiscard]] std::uint64_t listChanges() const noexcept { return m_listChanges; }

private:
    friend class ResourceRef;
    struct Slot;
    struct Watcher;
    struct KeyView {
        std::uint16_t type = 0;
        std::uint32_t variant = 0;
        std::string_view path;
    };
    struct KeyLess {
        using is_transparent = void;
        template <typename A, typename B> bool operator()(const A& a, const B& b) const noexcept {
            if (a.type != b.type) {
                return a.type < b.type;
            }
            if (a.variant != b.variant) {
                return a.variant < b.variant;
            }
            return std::string_view(a.path) < std::string_view(b.path);
        }
    };
    struct Key {
        std::uint16_t type = 0;
        std::uint32_t variant = 0;
        std::string path;
    };
    // Разобранный файл и время его изменения при чтении.
    struct DecodedFile {
        std::shared_ptr<void> decoded;
        std::optional<std::int64_t> modified;
    };

    template <typename T> [[nodiscard]] std::uint16_t typeOf() const;
    [[nodiscard]] std::uint16_t addType(std::type_index type, std::unique_ptr<detail::ResourceTypeRecord> record);

    // Ресурс по ключу или новый (status Loading); created — новый ли.
    SlotKey acquireSlot(std::uint16_t type, std::string_view path, std::uint32_t variant, bool& created);
    void startLoad(SlotKey slotKey, ReadPriority priority);
    // Прочитать, разобрать и создать (или заменить на месте) сейчас. false — ошибка (у загруженного — в лог,
    // остаётся прежний объект).
    bool loadSync(SlotKey index);
    // Разобранное — в слот: замена на месте (replace), новый объект или ошибка. false — ошибка.
    bool installDecoded(SlotKey index, const std::shared_ptr<void>& decoded, std::optional<std::int64_t> modified,
                        std::string error);
    void finishLoad(SlotKey index, std::uint32_t request, Future<DecodedFile>& done);
    // Объект готов (первая загрузка или замена на месте; box == nullptr — объект слота уже заменён replace).
    void install(SlotKey index, std::unique_ptr<detail::ResourceBox> box, std::optional<std::int64_t> modified);
    void fail(SlotKey index, std::string error);
    void startCompose(SlotKey index, Future<std::unique_ptr<detail::ResourceBox>> build);
    void unload(SlotKey index);
    void notifyWaiters(SlotKey index);
    void notifyReload(SlotKey index);

    void installNow(SlotKey index, std::unique_ptr<detail::ResourceBox> box);
    // Колбэк, когда ресурс перестанет грузиться (готов или ошибка) — whenLoaded.
    void onSettled(SlotKey index, std::function<void()> callback);

    void addRef(SlotKey index) noexcept;
    void release(SlotKey index) noexcept;
    [[nodiscard]] const Slot* slotOf(const ResourceRef& ref) const noexcept;
    [[nodiscard]] static SlotKey keyOf(const ResourceRef& ref) noexcept { return ref.m_key; }

    // Опрос файлов: файл слота прочитан — в список опроса (с временем изменения при чтении); выгружен — из списка.
    void watchSlot(SlotKey index, std::optional<std::int64_t> modified);
    void unwatchFile(const std::string& path);

    std::vector<std::unique_ptr<detail::ResourceTypeRecord>> m_types;
    std::map<std::type_index, std::uint16_t> m_typeIds;
    // Ресурсы подряд (плотный массив, M12d): хэндл — индекс слота и поколение. Ссылка на Slot верна до следующей
    // вставки или выгрузки — функции берут слот заново по ключу после всего, что может загрузить или выгрузить.
    SlotMap<Slot> m_slots;
    std::map<Key, SlotKey, KeyLess> m_index;
    std::size_t m_budget = 0;
    std::uint64_t m_bytes = 0;
    std::uint64_t m_clock = 0; // часы «последнего использования» (кто дольше без ссылок — выгружается первым)
    std::uint64_t m_listChanges = 0;
    std::vector<std::uint64_t> m_loads; // по типам
    std::vector<std::uint64_t> m_reloads;
    std::uint64_t m_id = 0;
    std::unique_ptr<Watcher> m_watcher;
    bool m_destroying = false;
};

// --- шаблоны ------------------------------------------------------------------------------------

template <typename T> std::uint16_t Resources::typeOf() const {
    const auto it = m_typeIds.find(std::type_index(typeid(T)));
    if (it == m_typeIds.end()) {
        throw std::logic_error("тип ресурса не зарегистрирован в реестре");
    }
    return it->second;
}

template <typename T, typename Decoded> void Resources::registerType(ResourceLoader<T, Decoded> loader) {
    auto record = std::make_unique<detail::ResourceTypeRecord>();
    record->name = std::move(loader.name);
    record->watch = loader.watch;
    record->decode = [decode = std::move(loader.decode)](Bytes&& bytes,
                                                         const ResourceKey& key) -> std::shared_ptr<void> {
        return std::make_shared<Decoded>(decode(std::move(bytes), key));
    };
    record->create = [create =
                          std::move(loader.create)](const std::shared_ptr<void>& decoded,
                                                    const ResourceKey& key) -> std::unique_ptr<detail::ResourceBox> {
        Decoded& value = *static_cast<Decoded*>(decoded.get());
        if (create) {
            return std::make_unique<detail::TypedBox<T>>(create(std::move(value), key));
        }
        if constexpr (std::is_same_v<T, Decoded>) {
            return std::make_unique<detail::TypedBox<T>>(std::move(value));
        } else {
            throw std::logic_error("у загрузчика ресурса нет create");
        }
    };
    record->assign = [](detail::ResourceBox& box, detail::ResourceBox& fresh) {
        static_cast<detail::TypedBox<T>&>(box).value = std::move(static_cast<detail::TypedBox<T>&>(fresh).value);
    };
    record->destroy = [destroy = std::move(loader.destroy)](detail::ResourceBox& box) {
        if (destroy) {
            destroy(static_cast<detail::TypedBox<T>&>(box).value);
        }
    };
    if (loader.replace) {
        record->replace = [replace = std::move(loader.replace)](
                              detail::ResourceBox& box, const std::shared_ptr<void>& decoded, const ResourceKey& key) {
            replace(static_cast<detail::TypedBox<T>&>(box).value, std::move(*static_cast<Decoded*>(decoded.get())),
                    key);
        };
    }
    record->memory = [memory = std::move(loader.memory)](const detail::ResourceBox& box) -> std::size_t {
        return memory ? memory(static_cast<const detail::TypedBox<T>&>(box).value) : 0;
    };
    (void)addType(std::type_index(typeid(T)), std::move(record));
}

template <typename T> void Resources::registerType(ComposedType<T> type) {
    auto record = std::make_unique<detail::ResourceTypeRecord>();
    record->name = std::move(type.name);
    record->composed = true;
    record->assign = [](detail::ResourceBox& box, detail::ResourceBox& fresh) {
        static_cast<detail::TypedBox<T>&>(box).value = std::move(static_cast<detail::TypedBox<T>&>(fresh).value);
    };
    record->destroy = [destroy = std::move(type.destroy)](detail::ResourceBox& box) {
        if (destroy) {
            destroy(static_cast<detail::TypedBox<T>&>(box).value);
        }
    };
    record->memory = [memory = std::move(type.memory)](const detail::ResourceBox& box) -> std::size_t {
        return memory ? memory(static_cast<const detail::TypedBox<T>&>(box).value) : 0;
    };
    (void)addType(std::type_index(typeid(T)), std::move(record));
}

template <typename T> Handle<T> Resources::load(std::string_view path, std::uint32_t variant, ReadPriority priority) {
    const std::uint16_t type = typeOf<T>();
    if (m_types[type]->composed) {
        throw std::logic_error("составной ресурс собирается через compose");
    }
    bool created = false;
    const SlotKey key = acquireSlot(type, path, variant, created);
    Handle<T> handle(this, key);
    if (created) {
        startLoad(key, priority);
    }
    return handle;
}

template <typename T> Handle<T> Resources::loadNow(std::string_view path, std::uint32_t variant) {
    const std::uint16_t type = typeOf<T>();
    if (m_types[type]->composed) {
        throw std::logic_error("составной ресурс собирается через compose");
    }
    bool created = false;
    const SlotKey key = acquireSlot(type, path, variant, created);
    Handle<T> handle(this, key);
    if (!handle.ready() && !handle.failed()) {
        (void)loadSync(key);
    }
    return handle;
}

template <typename T> Handle<T> Resources::find(std::string_view path, std::uint32_t variant) {
    const std::uint16_t type = typeOf<T>();
    const auto it = m_index.find(KeyView{type, variant, path});
    if (it == m_index.end()) {
        return {};
    }
    return Handle<T>(this, it->second);
}

template <typename T>
Handle<T> Resources::compose(std::string_view name, const std::function<Future<T>()>& build, std::uint32_t variant) {
    const std::uint16_t type = typeOf<T>();
    if (!m_types[type]->composed) {
        throw std::logic_error("файловый ресурс грузится через load");
    }
    bool created = false;
    const SlotKey key = acquireSlot(type, name, variant, created);
    Handle<T> handle(this, key);
    if (created) {
        startCompose(key, build().then([](Future<T>& done) -> std::unique_ptr<detail::ResourceBox> {
            if (done.failed()) {
                throw std::runtime_error(done.error());
            }
            return std::make_unique<detail::TypedBox<T>>(done.take());
        }));
    }
    return handle;
}

template <typename T>
Handle<T> Resources::composeNow(std::string_view name, const std::function<T()>& buildNow, std::uint32_t variant) {
    const std::uint16_t type = typeOf<T>();
    if (!m_types[type]->composed) {
        throw std::logic_error("файловый ресурс грузится через load");
    }
    bool created = false;
    const SlotKey key = acquireSlot(type, name, variant, created);
    Handle<T> handle(this, key);
    if (!handle.ready() && !handle.failed()) {
        std::unique_ptr<detail::ResourceBox> box;
        try {
            box = std::make_unique<detail::TypedBox<T>>(buildNow());
        } catch (const std::exception& e) {
            fail(key, e.what());
            return handle;
        }
        installNow(key, std::move(box));
    }
    return handle;
}

template <typename T> void Resources::recompose(const Handle<T>& handle, Future<T> rebuilt) {
    if (slotOf(handle) == nullptr) {
        return;
    }
    startCompose(keyOf(handle), rebuilt.then([](Future<T>& done) -> std::unique_ptr<detail::ResourceBox> {
        if (done.failed()) {
            throw std::runtime_error(done.error());
        }
        return std::make_unique<detail::TypedBox<T>>(done.take());
    }));
}

template <typename T> Future<Handle<T>> Resources::whenLoaded(const Handle<T>& handle) {
    if (!handle.valid()) {
        return Future<Handle<T>>::failure("пустой хэндл ресурса");
    }
    if (handle.ready()) {
        return Future<Handle<T>>::resolved(handle);
    }
    if (handle.failed()) {
        return Future<Handle<T>>::failure(handle.error());
    }
    Promise<Handle<T>> promise;
    Future<Handle<T>> result = promise.future();
    onSettled(keyOf(handle), [promise, handle]() mutable {
        if (handle.ready()) {
            promise.resolve(handle);
        } else {
            promise.reject(handle.error().empty() ? std::string("ресурс выгружен") : handle.error());
        }
    });
    return result;
}

} // namespace rccfrg::core
