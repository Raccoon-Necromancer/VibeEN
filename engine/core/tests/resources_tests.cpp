#include <rccfrg/core/event_bus.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/resources.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace rccfrg::core;

namespace {

using rccfrg::test::TempFolder;

std::string writeText(const std::filesystem::path& path, const std::string& content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
    return utf8Path(path);
}

// Переписать файл и сдвинуть время изменения вперёд: время файловой системы грубее, чем идут тесты.
void rewrite(const std::filesystem::path& path, const std::string& content, int secondsAhead) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << content;
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(secondsAhead));
}

// Колбэки очереди главного потока, которые тест не дождался, держат хэндлы: они удаляются до реестра (объявить
// после него). Так же плеер и редактор вызывают stopAsync до удаления реестра.
struct DropPendingCallbacks {
    DropPendingCallbacks() = default;
    DropPendingCallbacks(const DropPendingCallbacks&) = delete;
    DropPendingCallbacks& operator=(const DropPendingCallbacks&) = delete;
    ~DropPendingCallbacks() { stopAsync(); }
};

template <typename Condition> bool pumpUntil(Condition done, Resources* resources = nullptr) {
    for (int i = 0; i < 500 && !done(); ++i) {
        pumpCompletions();
        if (resources != nullptr) {
            resources->update();
        }
        if (!done()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    pumpCompletions();
    return done();
}

// Текстовый ресурс: разбор считается, «ERR» в файле — ошибка разбора, удаление записывается.
struct TextType {
    std::shared_ptr<std::atomic<int>> decodes = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::vector<std::string>> destroyed = std::make_shared<std::vector<std::string>>();

    void registerIn(Resources& resources, bool watch = true) const {
        resources.registerType(ResourceLoader<std::string>{
            .name = "text",
            .decode =
                [decodes = decodes](Bytes&& bytes, const ResourceKey& key) {
                    ++*decodes;
                    std::string text(bytes.begin(), bytes.end());
                    if (text == "ERR") {
                        throw std::runtime_error(key.path + ": плохой текст");
                    }
                    return text;
                },
            .create = {},
            .destroy = [destroyed = destroyed](std::string& text) { destroyed->push_back(text); },
            .memory = [](const std::string& text) { return text.size(); },
            .replace = {},
            .watch = watch});
    }
};

// Составной ресурс: склейка двух текстов (держит их хэндлы).
struct Joined {
    std::string text;
    Handle<std::string> left;
    Handle<std::string> right;
};

Future<Joined> join(Resources& resources, const std::string& a, const std::string& b) {
    Handle<std::string> left = resources.load<std::string>(a);
    Handle<std::string> right = resources.load<std::string>(b);
    std::vector<Future<Handle<std::string>>> parts;
    parts.push_back(resources.whenLoaded(left));
    parts.push_back(resources.whenLoaded(right));
    return whenAll(std::move(parts)).then([](Future<std::vector<Handle<std::string>>>& done) {
        if (done.failed()) {
            return Future<Joined>::failure(done.error());
        }
        std::vector<Handle<std::string>> handles = done.take();
        return Future<Joined>::resolved(Joined{*handles[0] + *handles[1], handles[0], handles[1]});
    });
}

} // namespace

TEST_CASE("Реестр: два load одного файла — одно чтение и один разбор, тот же ресурс") {
    const TempFolder folder("rccfrg_resources_once");
    const std::string path = writeText(folder / "a.txt", "альфа");
    Resources resources;
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);
    const std::uint64_t readsBefore = asyncStats().reads;

    Handle<std::string> first = resources.load<std::string>(path);
    Handle<std::string> second = resources.load<std::string>(path);
    CHECK(first == second);
    CHECK(first.loading());
    CHECK(first.get() == nullptr);
    REQUIRE(pumpUntil([&] { return !first.loading(); }));
    REQUIRE(first.ready());
    CHECK(*first == "альфа");
    CHECK(second.get() == first.get());
    CHECK(*text.decodes == 1);
    CHECK(asyncStats().reads - readsBefore == 1);

    Handle<std::string> third = resources.load<std::string>(path); // уже готов — без чтения
    CHECK(third.ready());
    CHECK(*text.decodes == 1);
    const ResourceStats stats = resources.stats();
    REQUIRE(stats.type("text") != nullptr);
    CHECK(stats.type("text")->count == 1);
    CHECK(stats.type("text")->loads == 1);
    CHECK(stats.type("text")->bytes == std::string("альфа").size());
}

TEST_CASE("Реестр: loadNow грузит сразу; find не грузит; ошибки чтения и разбора") {
    const TempFolder folder("rccfrg_resources_now");
    const std::string good = writeText(folder / "good.txt", "есть");
    const std::string bad = writeText(folder / "bad.txt", "ERR");
    Resources resources;
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);

    CHECK_FALSE(resources.find<std::string>(good).valid());
    Handle<std::string> now = resources.loadNow<std::string>(good);
    REQUIRE(now.ready());
    CHECK(*now == "есть");
    CHECK(resources.find<std::string>(good) == now);

    Handle<std::string> missing = resources.loadNow<std::string>(utf8Path(folder / fsPath("нет.txt")));
    CHECK(missing.failed());
    CHECK(missing.error().find("нет.txt") != std::string::npos);
    CHECK(missing.get() == nullptr);

    Handle<std::string> broken = resources.load<std::string>(bad);
    Future<Handle<std::string>> waited = resources.whenLoaded(broken);
    REQUIRE(pumpUntil([&] { return waited.ready(); }));
    CHECK(broken.failed());
    CHECK(waited.failed());
    CHECK(waited.error() == bad + ": плохой текст");

    // Ошибка помнится: второй load не читает файл снова — до reloadChanged или collect.
    const int decodes = *text.decodes;
    CHECK(resources.load<std::string>(bad).failed());
    CHECK(*text.decodes == decodes);
    broken.reset();
    (void)resources.reloadChanged();
    CHECK_FALSE(resources.find<std::string>(bad).valid());

    // Тип не зарегистрирован — ошибка программиста.
    CHECK_THROWS_AS((void)resources.load<int>(good), std::logic_error);
}

TEST_CASE("Реестр: ресурс без ссылок ждёт, пока память в бюджете; сверх — выгружаются самые давние") {
    const TempFolder folder("rccfrg_resources_budget");
    const std::string a = writeText(folder / "a.txt", "aaaa");
    const std::string b = writeText(folder / "b.txt", "bbbb");
    const std::string c = writeText(folder / "c.txt", "cccc");
    Resources resources(10);
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);

    {
        Handle<std::string> ha = resources.loadNow<std::string>(a);
        Handle<std::string> hb = resources.loadNow<std::string>(b);
        hb.reset(); // b отпущен раньше a
    }
    resources.update(); // 8 байт — в бюджете (list, в отличие от find и load, не считается обращением)
    CHECK(resources.list().size() == 2);
    CHECK(resources.stats().unused == 2);

    Handle<std::string> hc = resources.loadNow<std::string>(c); // 12 байт: c занят, b — самый давний
    resources.update();
    CHECK_FALSE(resources.find<std::string>(b).valid());
    CHECK(resources.find<std::string>(a).valid());
    CHECK(resources.find<std::string>(c).valid());
    CHECK(*text.destroyed == std::vector<std::string>{"bbbb"});

    // Занятые не выгружаются, даже если сверх бюджета.
    resources.setBudget(1);
    resources.update();
    CHECK_FALSE(resources.find<std::string>(a).valid());
    CHECK(hc.ready());
    CHECK(*hc == "cccc");

    // Вернулись к файлу — читается снова.
    hc.reset();
    CHECK(resources.collect() == 1);
    CHECK(resources.stats().count == 0);
    CHECK(resources.loadNow<std::string>(b).ready());
    CHECK(*text.decodes == 4);
}

TEST_CASE("Реестр: перезагрузка подменяет объект на месте — хэндлы и указатели верны, версия растёт") {
    const TempFolder folder("rccfrg_resources_reload");
    const std::filesystem::path file = folder / "r.txt";
    const std::string path = writeText(file, "старое");
    Resources resources;
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);
    std::vector<std::string> reloaded;
    // Перезагрузка — событие шины (M12e) с номером своего реестра.
    const Subscription listener = events().subscribe<ResourceReloaded>([&](const ResourceReloaded& reload) {
        CHECK(reload.registry == resources.id());
        reloaded.push_back(reload.type + " " + reload.path + " " + std::to_string(reload.version));
    });

    Handle<std::string> handle = resources.loadNow<std::string>(path);
    const std::string* address = handle.get();
    CHECK(resources.reloadChanged() == 0); // файл не менялся

    rewrite(file, "новое", 5);
    CHECK(resources.reloadChanged() == 1); // сразу: после команды — новый объект
    CHECK(handle.version() == 1);
    CHECK(handle.get() == address);
    CHECK(*handle == "новое");
    CHECK(*text.destroyed == std::vector<std::string>{"старое"});
    CHECK(reloaded == std::vector<std::string>{"text " + path + " 1"});
    CHECK(resources.stats().type("text")->reloads == 1);

    // Перезагрузка с ошибкой — прежний объект остаётся.
    rewrite(file, "ERR", 10);
    CHECK(resources.reloadChanged() == 0);
    CHECK(handle.ready());
    CHECK(*handle == "новое");
    CHECK(handle.version() == 1);
}

TEST_CASE("Реестр: загрузчик с replace перезагружает объект сам — без нового объекта и удаления прежнего") {
    const TempFolder folder("rccfrg_resources_replace");
    const std::filesystem::path file = folder / "t.txt";
    const std::string path = writeText(file, "один");
    Resources resources;
    const DropPendingCallbacks drop;
    // Объект — «номер» (как текстура в GPU) и текст; replace меняет текст, номер остаётся.
    struct Numbered {
        int id = 0;
        std::string text;
    };
    auto created = std::make_shared<int>(0);
    auto destroyed = std::make_shared<int>(0);
    resources.registerType(ResourceLoader<Numbered, std::string>{
        .name = "numbered",
        .decode = [](Bytes&& bytes, const ResourceKey&) { return std::string(bytes.begin(), bytes.end()); },
        .create = [created](std::string&& text, const ResourceKey&) { return Numbered{++*created, std::move(text)}; },
        .destroy = [destroyed](Numbered&) { ++*destroyed; },
        .memory = [](const Numbered& object) { return object.text.size(); },
        .replace =
            [](Numbered& object, std::string&& text, const ResourceKey&) {
                if (text == "ERR") {
                    throw std::runtime_error("плохой текст");
                }
                object.text = std::move(text);
            },
        .watch = true});

    const Handle<Numbered> handle = resources.loadNow<Numbered>(path);
    REQUIRE(handle.ready());
    CHECK(handle->id == 1);
    rewrite(file, "два", 5);
    CHECK(resources.reloadChanged() == 1);
    CHECK(handle->id == 1);
    CHECK(handle->text == "два");
    CHECK(handle.version() == 1);
    CHECK(*created == 1);
    CHECK(*destroyed == 0);
    CHECK(resources.stats().bytes == std::string("два").size());

    rewrite(file, "ERR", 10);
    CHECK(resources.reloadChanged() == 0);
    CHECK(handle->text == "два");
    CHECK(resources.reloadChanged() == 0); // время запомнено — тот же файл снова не читается
}

TEST_CASE("Реестр: опрос файлов в фоне — изменённый файл перечитывается сам; типы без опроса — нет") {
    const TempFolder folder("rccfrg_resources_watch");
    const std::filesystem::path watchedFile = folder / "w.txt";
    const std::string watched = writeText(watchedFile, "1");
    Resources resources;
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);
    Handle<std::string> handle = resources.loadNow<std::string>(watched);
    resources.setHotReload(true, std::chrono::milliseconds(20));
    CHECK(resources.hotReload());

    rewrite(watchedFile, "2", 5);
    REQUIRE(pumpUntil([&] { return handle.version() == 1; }, &resources));
    CHECK(*handle == "2");

    // Файл, загруженный при включённом опросе, — тоже.
    const std::filesystem::path laterFile = folder / "later.txt";
    Handle<std::string> later = resources.loadNow<std::string>(writeText(laterFile, "x"));
    rewrite(laterFile, "y", 5);
    REQUIRE(pumpUntil([&] { return later.version() == 1; }, &resources));
    CHECK(*later == "y");

    resources.setHotReload(false);
    CHECK_FALSE(resources.hotReload());

    // Тип без опроса (данные, которые перечитываются по команде редактора).
    Resources quiet;
    const DropPendingCallbacks dropQuiet;
    TextType data;
    data.registerIn(quiet, false);
    const std::filesystem::path dataFile = folder / "d.txt";
    Handle<std::string> doc = quiet.loadNow<std::string>(writeText(dataFile, "a"));
    quiet.setHotReload(true, std::chrono::milliseconds(20));
    rewrite(dataFile, "b", 5);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    pumpUntil([] { return false; }, &quiet);
    CHECK(doc.version() == 0);
    CHECK(quiet.reloadChanged() == 1); // команда редактора перечитывает и такие
    CHECK(doc.version() == 1);
    CHECK(*doc == "b");
}

TEST_CASE("Реестр: составной ресурс держит исходники, собирается один раз, пересобирается на месте") {
    const TempFolder folder("rccfrg_resources_compose");
    const std::string a = writeText(folder / "a.txt", "лево");
    const std::string b = writeText(folder / "b.txt", "право");
    Resources resources;
    const DropPendingCallbacks drop;
    TextType text;
    text.registerIn(resources);
    int builds = 0;
    std::vector<std::string> destroyed;
    resources.registerType(ComposedType<Joined>{.name = "joined",
                                                .destroy = [&](Joined& joined) { destroyed.push_back(joined.text); },
                                                .memory = [](const Joined& joined) { return joined.text.size(); }});
    const std::function<Future<Joined>()> build = [&] {
        ++builds;
        return join(resources, a, b);
    };

    Handle<Joined> first = resources.compose<Joined>("joined:ab", build);
    Handle<Joined> second = resources.compose<Joined>("joined:ab", build);
    CHECK(first == second);
    CHECK(builds == 1);
    Future<Handle<Joined>> ready = resources.whenLoaded(first);
    REQUIRE(pumpUntil([&] { return ready.ready(); }));
    REQUIRE(ready.ok());
    CHECK(first->text == "левоправо");
    CHECK(resources.stats().type("joined")->loads == 1);

    // Исходники заняты составным ресурсом.
    CHECK(resources.collect() == 0);
    CHECK(resources.find<std::string>(a).ready());

    const Joined* address = first.get();
    resources.recompose(first, Future<Joined>::resolved(Joined{"заново", {}, {}}));
    REQUIRE(pumpUntil([&] { return first.version() == 1; }));
    CHECK(first.get() == address);
    CHECK(first->text == "заново");
    CHECK(destroyed == std::vector<std::string>{"левоправо"});
    // Новый объект исходники не держит — они без ссылок.
    CHECK(resources.stats().type("text")->unused == 2);

    // Сборка с ошибкой — ошибка ресурса.
    Handle<Joined> broken = resources.compose<Joined>(
        "joined:bad", [&] { return join(resources, a, utf8Path(folder / fsPath("нет.txt"))); });
    REQUIRE(pumpUntil([&] { return !broken.loading(); }));
    CHECK(broken.failed());
    CHECK(broken.error().find("нет.txt") != std::string::npos);

    // composeNow — сразу.
    Handle<Joined> now = resources.composeNow<Joined>("joined:now", [] { return Joined{"сразу", {}, {}}; });
    REQUIRE(now.ready());
    CHECK(now->text == "сразу");

    first.reset();
    second.reset();
    broken.reset();
    now.reset();
    ready = {}; // значение обещания — тоже хэндл
    resources.collect();
    CHECK(resources.stats().count == 0);
}

TEST_CASE("Реестр: выгрузка отменяет чтение, ресурсы удаляются с реестром, список и статистика") {
    const TempFolder folder("rccfrg_resources_list");
    const std::string a = writeText(folder / "a.txt", "a");
    const std::string b = writeText(folder / "b.txt", "bb");
    TextType text;
    {
        Resources resources;
        const DropPendingCallbacks drop;
        text.registerIn(resources);
        Handle<std::string> ha = resources.loadNow<std::string>(a);
        Handle<std::string> hb = resources.loadNow<std::string>(b, 7); // другой вариант — другой ресурс
        Handle<std::string> hb0 = resources.loadNow<std::string>(b);
        CHECK_FALSE(hb == hb0);
        hb0.reset();
        const std::uint64_t changes = resources.listChanges();
        const std::vector<ResourceInfo> list = resources.list();
        REQUIRE(list.size() == 3);
        CHECK(list[0].path == a);
        CHECK(list[0].refs == 1);
        CHECK(list[0].status == ResourceStatus::Ready);
        CHECK(list[0].bytes == 1);
        const ResourceStats stats = resources.stats();
        CHECK(stats.count == 3);
        CHECK(stats.unused == 1);
        CHECK(stats.bytes == 5);
        ha.reset();
        CHECK(resources.listChanges() > changes);

        // Чтение в фоне, ресурс выгружен до результата — результат пропадает.
        const std::string c = writeText(folder / "c.txt", "c");
        Handle<std::string> pending = resources.load<std::string>(c);
        pending.reset();
        CHECK(resources.collect() == 2); // a и b варианта 0 (c ещё грузится — не трогается)
        pumpUntil([&] { return resources.find<std::string>(c).ready(); });
        CHECK(resources.collect() == 1);
        CHECK(resources.stats().count == 1); // только b варианта 7
    }
    // Реестр удалён — его объекты тоже.
    CHECK(text.destroyed->size() == 4);
}
