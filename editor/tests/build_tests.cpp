// Сборка игры (план M6d): значки, ZIP с выравниванием, ресурсы PE, лицензии, отбор файлов и конвейер
// целиком на демо — архив собранной игры загружается движком. Повреждённые ZIP, PE, манифест и таблица
// ресурсов шаблона APK (M7a) — понятная ошибка без чтения и записи за концом файла.

#include <rccfrg/build/arsc.hpp>
#include <rccfrg/build/axml.hpp>
#include <rccfrg/build/icons.hpp>
#include <rccfrg/build/licenses.hpp>
#include <rccfrg/build/pe_resources.hpp>
#include <rccfrg/build/pipeline.hpp>
#include <rccfrg/build/zip.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/pak.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/gameplay/game_data.hpp>
#include <rccfrg/gameplay/project_check.hpp>
#include <rccfrg/test/temp_folder.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace rccfrg;

namespace {

const std::string kDemo = std::string(RCCFRG_DEMO_DIR) + "/";
const std::string kData = std::string(RCCFRG_BUILD_TEST_DATA) + "/";

std::vector<std::uint8_t> readBytes(const std::string& path) {
    const auto bytes = core::readFile(path);
    REQUIRE_MESSAGE(bytes.has_value(), path);
    return *bytes;
}

render::Image solid(int width, int height, std::uint32_t rgba) {
    render::Image image;
    image.width = width;
    image.height = height;
    for (int i = 0; i < width * height; ++i) {
        image.pixels.push_back(static_cast<std::uint8_t>(rgba >> 24));
        image.pixels.push_back(static_cast<std::uint8_t>(rgba >> 16));
        image.pixels.push_back(static_cast<std::uint8_t>(rgba >> 8));
        image.pixels.push_back(static_cast<std::uint8_t>(rgba));
    }
    return image;
}

std::filesystem::path tempDir(const char* name) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

bool contains(const std::vector<std::string>& list, const std::string& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

// Числа little-endian в образцах двоичных форматов (правка образцов для тестов на повреждённые файлы).
std::uint16_t get16(const std::vector<std::uint8_t>& b, std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<std::uint32_t>(b.at(at)) |
                                      (static_cast<std::uint32_t>(b.at(at + 1)) << 8));
}

std::uint32_t get32(const std::vector<std::uint8_t>& b, std::size_t at) {
    return static_cast<std::uint32_t>(get16(b, at)) | (static_cast<std::uint32_t>(get16(b, at + 2)) << 16);
}

void set16(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    b.at(at) = static_cast<std::uint8_t>(v & 0xFF);
    b.at(at + 1) = static_cast<std::uint8_t>((v >> 8) & 0xFF);
}

void set32(std::vector<std::uint8_t>& b, std::size_t at, std::uint32_t v) {
    set16(b, at, v & 0xFFFF);
    set16(b, at + 2, v >> 16);
}

std::ptrdiff_t offset(std::size_t at) {
    return static_cast<std::ptrdiff_t>(at);
}

// Блоки формата ресурсов Android (тип — 2 байта, размер заголовка — 2, размер блока — 4) подряд в [from, to).
std::vector<std::size_t> chunks(const std::vector<std::uint8_t>& b, std::size_t from, std::size_t to) {
    std::vector<std::size_t> result;
    for (std::size_t at = from; at + 8 <= to; at += get32(b, at + 4)) {
        REQUIRE(get32(b, at + 4) >= 8);
        result.push_back(at);
    }
    return result;
}

} // namespace

TEST_CASE("Значки: квадрат без полей, размеры, .ico, значки APK") {
    // Красный квадрат 40×20 посреди прозрачной картинки 100×60.
    render::Image image = solid(100, 60, 0);
    for (int y = 20; y < 40; ++y) {
        for (int x = 30; x < 70; ++x) {
            std::uint8_t* p = &image.pixels[static_cast<std::size_t>(y * 100 + x) * 4];
            p[0] = 220;
            p[3] = 255;
        }
    }
    const render::Image square = build::squareIcon(image);
    CHECK(square.width == 40);
    CHECK(square.height == 40);
    const render::Image small = build::resizeImage(square, 10, 10);
    CHECK(small.width == 10);
    CHECK(small.pixels[(std::size_t{5} * 10 + 5) * 4] == 220); // середина — красная
    CHECK(small.pixels[(std::size_t{0} * 10 + 5) * 4 + 3] == 0); // верх — прозрачный (рисунок 40×20 посередине)
    const render::Image big = build::resizeImage(square, 80, 80);
    CHECK(big.pixels[(40 * 80 + 40) * 4 + 3] == 255);

    const std::vector<std::uint8_t> ico = build::makeIco(solid(64, 64, 0x3366CCFFu), {16, 32, 256});
    REQUIRE(ico.size() > 6 + 3 * 16);
    CHECK(ico[2] == 1);
    CHECK(ico[4] == 3);
    CHECK(ico[6] == 16);
    CHECK(ico[6 + 32] == 0); // 256 пишется нулём

    const render::Image disk = solid(512, 512, 0x2E7D32FFu);
    CHECK(build::edgeColor(disk) == 0x2E7D32u);
    const std::vector<build::AndroidIconSet> android = build::makeAndroidIcons(disk);
    REQUIRE(android.size() == 5);
    CHECK(android.front().density == "mdpi");
    const auto mdpi = render::decodePng(android.front().legacy);
    REQUIRE(mdpi);
    CHECK(mdpi->width == 48);
    const auto foreground = render::decodePng(android.back().foreground);
    REQUIRE(foreground);
    CHECK(foreground->width == 432); // 108 dp × 4
    CHECK(foreground->pixels[3] == 255); // слой непрозрачный — фон шаблона не виден
    const auto round = render::decodePng(android.back().round);
    REQUIRE(round);
    CHECK(round->width == 192);
    CHECK(round->pixels[3] == 0); // угол круглого — прозрачный
    CHECK(round->pixels[(96 * 192 + 96) * 4 + 3] == 255);
}

TEST_CASE("ZIP: туда и обратно, выравнивание несжатых файлов") {
    std::vector<build::ZipEntry> entries;
    entries.push_back(build::storedEntry("AndroidManifest.xml", {1, 2, 3}));
    entries.push_back(build::storedEntry("lib/arm64-v8a/libmain.so", std::vector<std::uint8_t>(5000, 7)));
    entries.push_back(build::storedEntry("assets/game.rccpak", {9, 9, 9, 9, 9}));
    build::ZipEntry deflated;
    deflated.name = "classes.dex";
    deflated.method = 8;
    deflated.data = {0x4b, 0x04, 0x00}; // как лежит — сжатым
    deflated.compressedSize = 3;
    deflated.size = 1;
    deflated.crc = 0x12345678u;
    entries.push_back(deflated);
    const std::vector<std::uint8_t> zip = build::writeZip(entries);
    std::string error;
    CHECK_MESSAGE(build::zipAligned(zip, error), error);
    const auto read = build::readZip(zip, error);
    REQUIRE_MESSAGE(read, error);
    REQUIRE(read->size() == 4);
    CHECK((*read)[1].name == "lib/arm64-v8a/libmain.so");
    CHECK((*read)[1].data == std::vector<std::uint8_t>(5000, 7));
    CHECK((*read)[1].crc == core::crc32((*read)[1].data));
    CHECK((*read)[3].method == 8);
    CHECK((*read)[3].data == deflated.data);
    CHECK((*read)[3].crc == 0x12345678u);
    CHECK(build::zipAlignment("lib/x86_64/libSDL3.so") == 16384);
    CHECK(build::zipAlignment("resources.arsc") == 4);
    CHECK_FALSE(build::readZip(std::vector<std::uint8_t>{1, 2, 3}, error));
}

TEST_CASE("ZIP: проверка выравнивания повреждённого архива — ошибка без чтения за концом") {
    const std::vector<std::uint8_t> zip = build::writeZip({build::storedEntry("a.txt", {1, 2, 3})});
    const std::size_t end = zip.size() - 22; // конец центрального каталога (без комментария)
    REQUIRE(get32(zip, end) == 0x06054b50u);
    const std::size_t directory = get32(zip, end + 16);
    std::string error;
    // Смещения и длины — из файла: начало каталога за 10 байт до конца файла, длина имени за концом каталога,
    // локальный заголовок за концом файла — раньше читалось за концом.
    {
        std::vector<std::uint8_t> b = zip;
        set32(b, end + 16, static_cast<std::uint32_t>(b.size() - 10));
        CHECK_FALSE(build::zipAligned(b, error));
        CHECK(error == "повреждён центральный каталог");
    }
    {
        std::vector<std::uint8_t> b = zip;
        set16(b, directory + 28, 0xFFFF);
        CHECK_FALSE(build::zipAligned(b, error));
        CHECK(error == "повреждён центральный каталог");
    }
    {
        std::vector<std::uint8_t> b = zip;
        set32(b, directory + 42, 0xFFFFFFF0u);
        CHECK_FALSE(build::zipAligned(b, error));
        CHECK(error == "a.txt: нет локального заголовка");
    }
}

TEST_CASE("ZIP: больше, чем вмещает ZIP без zip64, — пустой результат") {
    // Размеры и смещения в ZIP без zip64 — 32 бита, длина имени и число записей — 16: раньше лишнее молча
    // обрезалось, и APK выходил битым. Пределы проверяются до записи — данных сами записи не несут.
    build::ZipEntry big = build::storedEntry("assets/game.rccpak", {});
    big.size = 0x100000000ull;
    CHECK(build::writeZip({big}).empty());
    big.size = 0;
    big.compressedSize = 0x100000000ull;
    CHECK(build::writeZip({big}).empty());
    big.compressedSize = 0xFFFFFFFFull;
    CHECK_FALSE(build::writeZip({big}).empty());
    CHECK(build::writeZip({build::storedEntry(std::string(0x10000, 'a'), {})}).empty());
    CHECK_FALSE(build::writeZip({build::storedEntry(std::string(0xFFFF, 'a'), {})}).empty());
    std::vector<build::ZipEntry> many;
    for (int i = 0; i <= 0xFFFF; ++i) {
        many.push_back(build::storedEntry("f" + std::to_string(i), {}));
    }
    CHECK(build::writeZip(many).empty());
    many.pop_back();
    CHECK_FALSE(build::writeZip(many).empty());
}

TEST_CASE("Манифест APK шаблона: пакет, название, версия") {
    // Образец — AndroidManifest.xml из шаблона APK CI (assembleTemplate, aapt2).
    const std::vector<std::uint8_t> axml = readBytes(kData + "template-AndroidManifest.axml");
    std::string error;
    const auto before = build::readManifest(axml, error);
    REQUIRE_MESSAGE(before, error);
    CHECK(before->package == "dev.raccoonforge.player");
    CHECK(before->versionCode == 1);
    CHECK(before->versionName == "0.1.0");
    REQUIRE(before->labels.size() == 2); // <application> и <activity>: ссылка на @string/app_name
    CHECK(before->labels[0].starts_with("@0x7f"));

    build::ManifestPatch patch;
    patch.package = "dev.raccoonforge.game.meadow_demo";
    patch.label = "Енот на лугу";
    patch.versionName = "1.2.3";
    patch.versionCode = 7;
    const auto patched = build::patchManifest(axml, patch, error);
    REQUIRE_MESSAGE(patched, error);
    const auto after = build::readManifest(*patched, error);
    REQUIRE_MESSAGE(after, error);
    CHECK(after->package == "dev.raccoonforge.game.meadow_demo");
    CHECK(after->versionCode == 7);
    CHECK(after->versionName == "1.2.3");
    CHECK(after->labels == std::vector<std::string>{"Енот на лугу", "Енот на лугу"});
    // Второй раз — по уже правленому.
    patch.label = "Другая";
    const auto twice = build::patchManifest(*patched, patch, error);
    REQUIRE_MESSAGE(twice, error);
    CHECK(build::readManifest(*twice, error)->labels.front() == "Другая");
    CHECK_FALSE(build::readManifest(std::vector<std::uint8_t>{1, 2, 3, 4}, error));
}

TEST_CASE("Таблица ресурсов шаблона: файлы значков по плотностям") {
    // Образец — resources.arsc из шаблона APK CI: пути ресурсов укорочены (res/8c.png).
    const std::vector<std::uint8_t> arsc = readBytes(kData + "template-resources.arsc");
    std::string error;
    const auto files = build::launcherIconFiles(arsc, error);
    REQUIRE_MESSAGE(files, error);
    CHECK(files->size() == 15); // 5 плотностей × обычный, круглый, слой адаптивного
    for (const char* density : {"mdpi", "hdpi", "xhdpi", "xxhdpi", "xxxhdpi"}) {
        for (const char* kind : {"legacy", "round", "foreground"}) {
            const std::string what = std::string(density) + " " + kind;
            INFO(what);
            CHECK(std::any_of(files->begin(), files->end(), [&](const build::LauncherIconFile& f) {
                return f.density == density && f.kind == kind && f.path.starts_with("res/") && f.path.ends_with(".png");
            }));
        }
    }
}

TEST_CASE("Таблица ресурсов: повреждённые заголовки пакета и типа — ошибка без чтения за концом") {
    // Шаблон APK может быть чужим или повреждённым (rccfrg-build --android-template), а размеры заголовков,
    // число записей и смещения берутся из файла. Последний блок пакета в образце — блок типа (id 4) в самом
    // конце файла: правки ниже делают его блоком mipmap (id 2 в пуле типов).
    const std::vector<std::uint8_t> arsc = readBytes(kData + "template-resources.arsc");
    const std::vector<std::size_t> table = chunks(arsc, get16(arsc, 2), arsc.size());
    REQUIRE(table.size() == 2);
    const std::size_t package = table[1];
    REQUIRE(get16(arsc, package) == 0x0200);
    const std::size_t last = chunks(arsc, package + get16(arsc, package + 2), arsc.size()).back();
    REQUIRE(get16(arsc, last) == 0x0201);
    REQUIRE(last + get32(arsc, last + 4) == arsc.size());
    const std::size_t typeHeader = get16(arsc, last + 2);
    std::string error;
    // Блок короче: на cut байт меньше блок, пакет и вся таблица. Память вектора — точно по размеру: после
    // resize() прежняя ёмкость оставалась, и чтение за новым концом файла ASan не видел.
    const auto shorten = [&](std::vector<std::uint8_t>& b, std::uint32_t size) {
        const std::uint32_t cut = get32(b, last + 4) - size;
        set32(b, last + 4, size);
        set32(b, package + 4, get32(b, package + 4) - cut);
        set32(b, 4, get32(b, 4) - cut);
        b.resize(b.size() - cut);
        b.shrink_to_fit();
    };

    // Записей «много», а таблица смещений до конца файла — «записи нет» (0xFFFFFFFF, в 16-битной таблице —
    // 0xFFFF): такие пропускались до проверки записи, и цикл читал таблицу дальше конца блока и файла.
    for (const std::uint8_t flags : {std::uint8_t{0}, std::uint8_t{0x02}}) {
        INFO("флаги блока типа: " << int{flags});
        std::vector<std::uint8_t> b = arsc;
        b[last + 8] = 2;
        b[last + 9] = flags;
        set32(b, last + 12, 0x10000000);
        set16(b, last + 34, 160);
        std::fill(b.begin() + offset(last + typeHeader), b.end(), std::uint8_t{0xFF});
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (блок типа)");
    }
    // Начало записей за концом блока.
    {
        std::vector<std::uint8_t> b = arsc;
        set32(b, last + 16, get32(b, last + 4) + 4);
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (блок типа)");
    }
    // Граница таблицы смещений при каждом размере её элемента: 4 байта на запись (без флагов — обычный
    // случай, и разреженная таблица — флаг 0x01, также вместе с 0x02) и 2 байта (флаг 0x02). Таблица ровно до
    // конца блока — не ошибка, значки остальных блоков находятся; на одну запись больше — ошибка. Блок с
    // плоской таблицей — mipmap, и цикл читает её до самого конца блока и файла (записей нет: все 0xFFFFFFFF
    // или 0xFFFF, начало записей — конец блока); разреженный — нет (его элементы — номер и смещение записи,
    // а не «записи нет»), для него — только проверка размера.
    {
        struct Offsets {
            std::uint8_t flags;
            std::uint32_t step;
            bool mipmap;
        };
        const std::uint32_t chunkSize = get32(arsc, last + 4);
        for (const Offsets offsets :
             {Offsets{0x00, 4, true}, Offsets{0x01, 4, false}, Offsets{0x03, 4, false}, Offsets{0x02, 2, true}}) {
            REQUIRE((chunkSize - typeHeader) % offsets.step == 0);
            const std::uint32_t fits = static_cast<std::uint32_t>((chunkSize - typeHeader) / offsets.step);
            for (const std::uint32_t count : {fits, fits + 1}) {
                INFO("флаги блока типа: " << int{offsets.flags} << ", записей: " << count << ", помещается: " << fits);
                std::vector<std::uint8_t> b = arsc;
                if (offsets.mipmap) {
                    b[last + 8] = 2;
                    set16(b, last + 34, 160);
                }
                b[last + 9] = offsets.flags;
                set32(b, last + 12, count);
                set32(b, last + 16, chunkSize);
                std::fill(b.begin() + offset(last + typeHeader), b.end(), std::uint8_t{0xFF});
                const auto files = build::launcherIconFiles(b, error);
                if (count == fits) {
                    REQUIRE_MESSAGE(files, error);
                    CHECK(files->size() == 15);
                } else {
                    CHECK_FALSE(files);
                    CHECK(error == "таблица ресурсов повреждена (блок типа)");
                }
            }
        }
    }
    // Заголовок блока типа короче 20 байт (до конфигурации): id, флаги, число и начало записей (байты 8–19)
    // — уже не заголовок, а в блоке в 12 байт в конце файла — и за концом файла.
    {
        std::vector<std::uint8_t> b = arsc;
        set16(b, last + 2, 16);
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (блок типа)");
    }
    {
        std::vector<std::uint8_t> b = arsc;
        set16(b, last + 2, 8);
        shorten(b, 12);
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (блок типа)");
    }
    // Блок типа в 24 байта с заголовком в 84: плотность (смещение 34) читалась за концом файла.
    {
        std::vector<std::uint8_t> b = arsc;
        b[last + 8] = 2;
        shorten(b, 24);
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (блок типа)");
    }
    // Заголовок в 34 байта (конфигурация короче поля плотности) и без записей — не ошибка: у такого блока
    // плотности нет, он пропускается, а значки остальных блоков находятся.
    {
        std::vector<std::uint8_t> b = arsc;
        b[last + 8] = 2;
        set16(b, last + 2, 34);
        set32(b, last + 12, 0);
        set32(b, last + 16, 34);
        set32(b, last + 20, 14);
        shorten(b, 34);
        const auto files = build::launcherIconFiles(b, error);
        REQUIRE_MESSAGE(files, error);
        CHECK(files->size() == 15);
    }
    // То же с одной записью: на месте плотности (смещение 34) — таблица смещений записей, и её первое слово
    // (160) похоже на плотность mdpi. Блок без плотности пропускается — смещение 160 не считается записью
    // (оно за концом блока в 40 байт).
    {
        std::vector<std::uint8_t> b = arsc;
        b[last + 8] = 2;
        b[last + 9] = 0;
        set16(b, last + 2, 34);
        set32(b, last + 12, 1);
        set32(b, last + 16, 38);
        set32(b, last + 20, 14);
        set32(b, last + 34, 160);
        shorten(b, 40);
        const auto files = build::launcherIconFiles(b, error);
        REQUIRE_MESSAGE(files, error);
        CHECK(files->size() == 15);
    }
    // Заголовок пакета (288 байт) длиннее самого пакета в конце файла: смещения пулов типов и ключей
    // (поля на 268 и 276) читались за концом файла.
    {
        std::vector<std::uint8_t> b(arsc.begin(), arsc.begin() + offset(package + 8));
        set32(b, package + 4, 8);
        set32(b, 4, static_cast<std::uint32_t>(b.size()));
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "таблица ресурсов повреждена (пакет)");
    }
    // Пул типов — у самого конца файла: его заголовок (28 байт) не помещается (исправление M7a).
    {
        std::vector<std::uint8_t> b = arsc;
        set32(b, package + 268, static_cast<std::uint32_t>(b.size() - 20 - package));
        CHECK_FALSE(build::launcherIconFiles(b, error));
        CHECK(error == "манифест повреждён (пул строк)");
    }
}

TEST_CASE("Манифест: повреждённые заголовок элемента и пул строк — ошибка без чтения за концом") {
    const std::vector<std::uint8_t> axml = readBytes(kData + "template-AndroidManifest.axml");
    const std::vector<std::size_t> list = chunks(axml, get16(axml, 2), axml.size());
    const std::size_t pool = list.front();
    REQUIRE(get16(axml, pool) == 0x0001);
    const auto element =
        std::find_if(list.begin(), list.end(), [&](std::size_t at) { return get16(axml, at) == 0x0102; });
    REQUIRE(element != list.end());
    REQUIRE(list.back() + get32(axml, list.back() + 4) == axml.size());
    // Ошибка — и при чтении, и при правке манифеста.
    const auto fails = [&](const std::vector<std::uint8_t>& b, const std::string& expected) {
        std::string error;
        CHECK_FALSE(build::readManifest(b, error));
        CHECK(error == expected);
        error.clear();
        CHECK_FALSE(build::patchManifest(b, build::ManifestPatch{"a.b", "Игра", "1.0", 2}, error));
        CHECK(error == expected);
    };

    // Размер заголовка элемента — из файла: 0xFFF0 уводил чтение полей элемента (имя, число атрибутов) на
    // 64 КБ за конец файла.
    {
        INFO("заголовок элемента 0xFFF0");
        std::vector<std::uint8_t> b = axml;
        set16(b, *element + 2, 0xFFF0);
        fails(b, "манифест повреждён (элемент)");
    }
    // Заголовок элемента короче заголовка узла ResXMLTree_node (16 байт: заголовок блока, номер строки,
    // комментарий): поля элемента ложились на сам заголовок узла, и имя и число атрибутов брались из чужих
    // полей. Android такой элемент тоже отвергает (ResXMLParser::nextNode: заголовок узла — от 16 байт).
    for (const std::uint16_t header :
         {std::uint16_t{0}, std::uint16_t{4}, std::uint16_t{7}, std::uint16_t{8}, std::uint16_t{15}}) {
        INFO("заголовок элемента " << header);
        std::vector<std::uint8_t> b = axml;
        set16(b, *element + 2, header);
        fails(b, "манифест повреждён (элемент)");
    }
    // Граница: заголовок ровно в 16 байт (как в шаблоне) — манифест читается и правится.
    {
        INFO("заголовок элемента 16");
        REQUIRE(get16(axml, *element + 2) == 16);
        std::string error;
        CHECK_MESSAGE(build::readManifest(axml, error), error);
        CHECK_MESSAGE(build::patchManifest(axml, build::ManifestPatch{"a.b", "Игра", "1.0", 2}, error), error);
    }
    // Последний блок файла (24 байта) объявлен элементом: поля элемента (20 байт после заголовка в 16)
    // выходят за конец блока и файла.
    {
        INFO("короткий элемент в конце файла");
        std::vector<std::uint8_t> b = axml;
        set16(b, list.back(), 0x0102);
        fails(b, "манифест повреждён (элемент)");
    }
    // Пул строк в конце файла короче своего заголовка в 28 байт (исправление M7a).
    {
        INFO("пул строк в 8 байт");
        std::vector<std::uint8_t> b(axml.begin(), axml.begin() + offset(pool + 8));
        set32(b, 4, static_cast<std::uint32_t>(b.size()));
        set32(b, pool + 4, 8);
        fails(b, "манифест повреждён (пул строк)");
    }
    // Смещение строки — за 2 байта до конца пула: длина строки (2–4 байта) — уже за пулом (исправление M7a).
    {
        INFO("строка у конца пула");
        std::vector<std::uint8_t> b = axml;
        set32(b, pool + get16(b, pool + 2), get32(b, pool + 4) - get32(b, pool + 20) - 2);
        fails(b, "манифест повреждён (строка за концом пула)");
    }
}

TEST_CASE("Ресурсы PE: значок и версия заменяются, прочее — как было") {
    const std::vector<std::uint8_t> exe = readBytes(kData + "tiny.exe");
    std::string error;
    const auto before = build::readExeResources(exe, error);
    REQUIRE_MESSAGE(before, error);
    CHECK(before->iconGroups == 1);
    CHECK(before->iconSizes == std::vector<int>{16, 32});
    CHECK(before->fileDescription == "Tiny");
    CHECK(before->manifest);

    build::ExeResourcesPatch patch;
    patch.ico = build::makeIco(solid(300, 300, 0x2E7D32FFu), build::kIcoSizes);
    build::VersionInfo version;
    version.version = "1.2.3";
    version.title = "Енот на лугу";
    version.author = "Енот";
    version.fileName = "meadow-demo.exe";
    version.internalName = "meadow-demo";
    patch.version = version;
    const auto patched = build::patchExeResources(exe, patch, error);
    REQUIRE_MESSAGE(patched, error);
    const auto after = build::readExeResources(*patched, error);
    REQUIRE_MESSAGE(after, error);
    CHECK(after->iconGroups == 1);
    CHECK(after->iconSizes == build::kIcoSizes);
    CHECK(after->fileDescription == "Енот на лугу");
    CHECK(after->fileVersion == "1.2.3.0");
    CHECK(after->companyName == "Енот");
    CHECK(after->manifest);
    // Код программы не тронут: начало файла до таблицы разделов — то же (кроме счётчиков в заголовке).
    CHECK(std::equal(exe.begin() + 0x400, exe.begin() + 0x600, patched->begin() + 0x400));

    // Повторная правка уже правленой программы.
    patch.ico = build::makeIco(solid(64, 64, 0xFF0000FFu), {16, 48});
    patch.version->title = "Второй раз";
    const auto twice = build::patchExeResources(*patched, patch, error);
    REQUIRE_MESSAGE(twice, error);
    const auto again = build::readExeResources(*twice, error);
    REQUIRE_MESSAGE(again, error);
    CHECK(again->iconSizes == std::vector<int>{16, 48});
    CHECK(again->fileDescription == "Второй раз");

    CHECK_FALSE(build::patchExeResources(std::vector<std::uint8_t>{'M', 'Z'}, patch, error));
}

TEST_CASE("Ресурсы PE: смещения и размеры из повреждённой программы — в пределах файла") {
    const std::vector<std::uint8_t> exe = readBytes(kData + "tiny.exe");
    const std::uint32_t pe = get32(exe, 0x3C);
    REQUIRE(get16(exe, pe + 24) == 0x20b); // образец — PE32+
    const build::ExeResourcesPatch patch;
    const auto fails = [&](const std::vector<std::uint8_t>& b, const std::string& expected) {
        std::string error;
        CHECK_FALSE(build::readExeResources(b, error));
        CHECK(error == expected);
        error.clear();
        CHECK_FALSE(build::patchExeResources(b, patch, error));
        CHECK(error == expected);
    };
    // e_lfanew у конца 32-битного диапазона: pe + 24 в 32 битах переполнялось, проверка проходила, и memcmp
    // читал за 4 ГБ от начала файла (исправление M7a). И граница: заголовок PE (24 байта) не помещается.
    for (const std::uint32_t lfanew : {0xFFFFFFF0u, 0xFFFFFFE8u, static_cast<std::uint32_t>(exe.size() - 23)}) {
        INFO("e_lfanew = " << lfanew);
        std::vector<std::uint8_t> b = exe;
        set32(b, 0x3C, lfanew);
        fails(b, "это не программа Windows (нет заголовка PE)");
    }
    // Длина значения строки версии — из файла: значение читается только внутри своей записи (раньше при
    // длине 0x7FFF — до 64 КБ за концом ресурса версии).
    {
        std::vector<std::uint8_t> b = exe;
        const std::u16string key = u"FileDescription";
        std::vector<std::uint8_t> keyBytes;
        for (const char16_t c : key) {
            keyBytes.push_back(static_cast<std::uint8_t>(c & 0xFF));
            keyBytes.push_back(static_cast<std::uint8_t>(c >> 8));
        }
        const auto found = std::search(b.begin(), b.end(), keyBytes.begin(), keyBytes.end());
        REQUIRE(found != b.end());
        const std::size_t node = static_cast<std::size_t>(found - b.begin()) - 6;
        REQUIRE(get16(b, node + 2) == 5); // "Tiny" и ноль
        set16(b, node + 2, 0x7FFF);
        std::string error;
        const auto info = build::readExeResources(b, error);
        REQUIRE_MESSAGE(info, error);
        CHECK(info->fileDescription == "Tiny");
        // Без нуля в конце значение кончается вместе с записью (50 байт: значение — с 40-го, «Tiny» и ноль),
        // а не на следующей записи (за ней — 2 байта выравнивания и запись FileVersion).
        REQUIRE(get16(b, node) == 50);
        b[node + 48] = 'X';
        b[node + 50] = 'Y';
        const auto unterminated = build::readExeResources(b, error);
        REQUIRE_MESSAGE(unterminated, error);
        CHECK(unterminated->fileDescription == "TinyX");
    }
    // Подпись (каталог безопасности) — со смещения 1 до конца файла: файл обрезался до 1 байта, и при пустых
    // ресурсах и выравнивании 16 байт заголовки (новый раздел, счётчики) писались за концом буфера. Подпись
    // не за данными разделов не отрезается — программа остаётся целой.
    {
        std::vector<std::uint8_t> b = exe;
        set32(b, pe + 24 + 36, 16); // FileAlignment
        const std::size_t resources = pe + 24 + 112 + 16; // каталог данных 2 (ресурсы)
        const std::size_t security = pe + 24 + 112 + 32; // каталог данных 4 (подпись)
        set32(b, resources, 0);
        set32(b, resources + 4, 0);
        set32(b, security, 1);
        set32(b, security + 4, static_cast<std::uint32_t>(b.size() - 1));
        std::string error;
        const auto patched = build::patchExeResources(b, patch, error);
        REQUIRE_MESSAGE(patched, error);
        CHECK(std::equal(b.begin() + 0x400, b.begin() + 0x600, patched->begin() + 0x400)); // код программы
        CHECK(get32(*patched, security) == 0);
        CHECK_MESSAGE(build::readExeResources(*patched, error), error);
    }
    // Файл кончается сразу за таблицей разделов или внутри места под заголовок нового раздела: разделы
    // пустые, ресурсов и подписи нет, выравнивание 1 — после дерева ресурсов (16 байт) заголовок нового
    // раздела (40 байт) писался за концом буфера. Граница: место (40 байт) есть целиком — правится.
    for (const std::size_t room : {std::size_t{0}, std::size_t{10}, std::size_t{39}, std::size_t{40}}) {
        INFO("за таблицей разделов байт: " << room);
        const std::size_t sections = get16(exe, pe + 6);
        const std::size_t sectionTable = pe + 24 + get16(exe, pe + 20);
        const std::size_t newHeaderEnd = sectionTable + 40 * sections + 40; // конец заголовка нового раздела
        std::vector<std::uint8_t> b(exe.begin(), exe.begin() + offset(sectionTable + 40 * sections + room));
        // SizeOfHeaders: при нехватке места — как в образце (больше файла): по заголовкам место есть, его нет
        // только по размеру файла. При 40 байтах — ровно до конца файла, как у целого PE (заголовки не длиннее
        // файла): место под новый раздел — впритык и по SizeOfHeaders, и по размеру файла.
        REQUIRE(get32(b, pe + 24 + 60) >= newHeaderEnd);
        if (room == 40) {
            REQUIRE(b.size() == newHeaderEnd);
            set32(b, pe + 24 + 60, static_cast<std::uint32_t>(newHeaderEnd));
        }
        for (std::size_t i = 0; i < sections; ++i) {
            set32(b, sectionTable + 40 * i + 16, 0); // SizeOfRawData
            set32(b, sectionTable + 40 * i + 20, 0); // PointerToRawData
        }
        set32(b, pe + 24 + 36, 1); // FileAlignment
        for (const std::size_t directory : {std::size_t{2}, std::size_t{4}}) { // ресурсы и подпись
            set32(b, pe + 24 + 112 + 8 * directory, 0);
            set32(b, pe + 24 + 112 + 8 * directory + 4, 0);
        }
        std::string error;
        CHECK_MESSAGE(build::readExeResources(b, error), error);
        const auto patched = build::patchExeResources(b, patch, error);
        if (room < 40) {
            CHECK_FALSE(patched);
            CHECK(error == "в заголовке программы нет места для нового раздела ресурсов");
        } else {
            REQUIRE_MESSAGE(patched, error);
            const std::size_t added = sectionTable + 40 * sections;
            CHECK(get16(*patched, pe + 6) == sections + 1);
            CHECK(std::string(patched->begin() + offset(added), patched->begin() + offset(added + 5)) == ".rsrc");
            CHECK(get32(*patched, added + 20) == newHeaderEnd); // данные раздела — сразу за заголовками
            CHECK_MESSAGE(build::readExeResources(*patched, error), error);
            // Граница по SizeOfHeaders: та же программа, заголовки на байт короче. По размеру файла место
            // есть, по заголовкам — нет: в целой программе за ними начинаются данные первого раздела, и
            // заголовок нового раздела лёг бы на них.
            std::vector<std::uint8_t> copy = b;
            set32(copy, pe + 24 + 60, static_cast<std::uint32_t>(newHeaderEnd - 1));
            CHECK_MESSAGE(build::readExeResources(copy, error), error);
            CHECK_FALSE(build::patchExeResources(copy, patch, error));
            CHECK(error == "в заголовке программы нет места для нового раздела ресурсов");
            // Вторая сторона той же границы — данные первого раздела: заголовки впритык, но данные раздела 0
            // (1 байт) начинаются на байт раньше конца места под новый заголовок и легли бы под него.
            copy = b;
            set32(copy, sectionTable + 16, 1); // SizeOfRawData
            set32(copy, sectionTable + 20, static_cast<std::uint32_t>(newHeaderEnd - 1)); // PointerToRawData
            CHECK_MESSAGE(build::readExeResources(copy, error), error);
            CHECK_FALSE(build::patchExeResources(copy, patch, error));
            CHECK(error == "в заголовке программы нет места для нового раздела ресурсов");
        }
    }
    // Выравнивание из файла: FileAlignment 0xFFFFFE00 раздувал программу в 4,6 КБ до 4 и 8 ГБ нулей
    // (bad_alloc, rccfrg-build падал). Выравнивания — степени двойки, FileAlignment — до 64 КБ,
    // SectionAlignment — не меньше FileAlignment.
    struct Alignments {
        std::uint32_t file = 0;
        std::uint32_t section = 0;
    };
    for (const Alignments alignments :
         {Alignments{0xFFFFFE00u, 0x1000u}, Alignments{0x20000u, 0x20000u}, Alignments{0x300u, 0x1000u},
          Alignments{0x200u, 0x1800u}, Alignments{0x1000u, 0x200u}, Alignments{0u, 0x1000u}, Alignments{0x200u, 0u}}) {
        INFO("FileAlignment = " << alignments.file << ", SectionAlignment = " << alignments.section);
        std::vector<std::uint8_t> b = exe;
        set32(b, pe + 24 + 32, alignments.section);
        set32(b, pe + 24 + 36, alignments.file);
        fails(b, "повреждён заголовок PE");
    }
    // Адрес нового раздела или конец образа — за 4 ГБ (последний раздел у конца адресного пространства,
    // SectionAlignment 2 ГБ): в 32 битах они заворачивались в 0, и ресурсы ложились на начало образа.
    {
        const std::size_t sectionTable = pe + 24 + get16(exe, pe + 20);
        const std::size_t lastSection = sectionTable + std::size_t{40} * (get16(exe, pe + 6) - 1u);
        std::vector<std::uint8_t> high = exe;
        set32(high, lastSection + 12, 0xFFFFF000u); // VirtualAddress
        std::vector<std::uint8_t> wide = exe;
        set32(wide, pe + 24 + 32, 0x80000000u); // SectionAlignment
        for (const std::vector<std::uint8_t>* b : {&high, &wide}) {
            std::string error;
            CHECK_MESSAGE(build::readExeResources(*b, error), error);
            CHECK_FALSE(build::patchExeResources(*b, patch, error));
            CHECK(error == "образ программы — у предела 4 ГБ: нет адресов для нового раздела ресурсов");
        }
    }
    // PE32+ с необязательным заголовком в 100 байт (меньше 112) и файлом, обрезанным по его конец: число
    // каталогов данных (смещение 108) читалось за концом файла (исправление M7a).
    {
        std::vector<std::uint8_t> b(exe.begin(), exe.begin() + offset(pe + 24 + 100));
        set16(b, pe + 20, 100);
        fails(b, "повреждён заголовок PE");
    }
}

TEST_CASE("Лицензии: таблицы LICENSES.md демо, тексты, пути") {
    const auto bytes = readBytes(kDemo + "assets/LICENSES.md");
    const std::string text(bytes.begin(), bytes.end());
    const build::LicenseList list =
        build::parseLicenses(text, "assets/", [](const std::string& path) { return core::fileExists(kDemo + path); });
    CHECK(list.missing.empty());
    const auto font = std::find_if(list.files.begin(), list.files.end(), [](const build::LicensedFile& f) {
        return f.path == "assets/fonts/Inter-Regular.ttf";
    });
    REQUIRE(font != list.files.end());
    CHECK(font->license.find("SIL Open Font License") != std::string::npos);
    const auto music = std::find_if(list.files.begin(), list.files.end(), [](const build::LicensedFile& f) {
        return f.path == "assets/audio/music/meadow.ogg";
    });
    REQUIRE(music != list.files.end());
    CHECK(music->license == "CC0 1.0");
    CHECK(contains(list.texts, "assets/fonts/OFL.txt"));

    CHECK(build::tableCells("| `a.png` | b | c |") == std::vector<std::string>{"`a.png`", "b", "c"});
    CHECK(build::tableCells("текст").empty());
    CHECK(build::backtickedPaths("см. `fonts/OFL.txt` и `не путь`") == std::vector<std::string>{"fonts/OFL.txt"});
    CHECK(build::looksLikeLicenseText("fonts/OFL.txt"));
    CHECK(build::looksLikeLicenseText("LICENSE"));
    CHECK_FALSE(build::looksLikeLicenseText("music/meadow.ogg"));

    const build::LicenseList broken = build::parseLicenses("| Файл | Лицензия |\n|---|---|\n| `nope.png` | CC0 |\n",
                                                           "assets/", [](const std::string&) { return false; });
    CHECK(broken.missing == std::vector<std::string>{"nope.png"});
}

TEST_CASE("Отбор файлов демо: только нужные и весь проект") {
    const gameplay::ProjectData data =
        gameplay::loadProjectData(kDemo + "game.rccfrg", gameplay::diskFiles(data::ProjectPaths(kDemo)));
    REQUIRE(data.issues.empty());
    const auto refs = gameplay::collectAssetRefs(data.game, gameplay::diskFiles(data.game.paths));
    const build::GameFiles used = build::selectGameFiles(data.game, refs, "game.rccfrg", false, "build/");
    CHECK(contains(used.files, "assets/characters/hero.png"));
    CHECK(contains(used.files, "assets/characters/hero.meta.json"));
    CHECK(contains(used.files, "data/maps/index.json"));
    CHECK(contains(used.files, "plugins/chatter/main.js"));
    CHECK(contains(used.files, "plugins/chatter/plugin.json"));
    CHECK_FALSE(contains(used.files, "game.rccfrg")); // идёт в архив отдельно
    CHECK_FALSE(contains(used.files, "assets/LICENSES.md")); // лицензии — в licenses/
    CHECK_FALSE(contains(used.files, "README.md"));
    for (const std::string& file : used.files) {
        CHECK_FALSE(file.ends_with("rccfrg.d.ts"));
    }
    const build::GameFiles all = build::selectGameFiles(data.game, refs, "game.rccfrg", true, "build/");
    CHECK(all.files.size() > used.files.size());
    CHECK(contains(all.files, "assets/LICENSES.md"));
    CHECK(contains(all.files, "README.md"));

    // «Всегда включать» (build.include): файл assets/ без ссылок из данных идёт в игру и не числится среди
    // не попавших в неё (исправление M7a); при «весь проект» он — среди файлов без ссылок. В демо таких файлов
    // нет: ссылки на hero.png убраны из списка.
    const std::string hero = "assets/characters/hero.png";
    std::vector<gameplay::AssetRef> withoutHero = refs;
    std::erase_if(withoutHero, [&](const gameplay::AssetRef& ref) { return ref.path == hero; });
    const build::GameFiles unreferenced =
        build::selectGameFiles(data.game, withoutHero, "game.rccfrg", false, "build/");
    CHECK_FALSE(contains(unreferenced.files, hero));
    CHECK(contains(unreferenced.unused, hero));
    gameplay::GameData game = data.game;
    game.project.build.include = {"assets/characters/", "assets/nope.png"};
    const build::GameFiles included = build::selectGameFiles(game, withoutHero, "game.rccfrg", false, "build/");
    CHECK(contains(included.files, hero));
    CHECK_FALSE(contains(included.unused, hero));
    CHECK(included.missingIncludes == std::vector<std::string>{"assets/nope.png"});
    const build::GameFiles includedAll = build::selectGameFiles(game, withoutHero, "game.rccfrg", true, "build/");
    CHECK(contains(includedAll.files, hero));
    CHECK(contains(includedAll.unused, hero));
    CHECK(build::gameFileName(data.game.project) == "meadow-demo");
}

TEST_CASE("Отбор файлов демо: файлы выключенных возможностей не берутся (M14b)") {
    const gameplay::ProjectData data =
        gameplay::loadProjectData(kDemo + "game.rccfrg", gameplay::diskFiles(data::ProjectPaths(kDemo)));
    REQUIRE(data.issues.empty());
    gameplay::GameData game = data.game;
    const auto refs = gameplay::collectAssetRefs(game, gameplay::diskFiles(game.paths));
    const auto feature = [&](const std::string& path) {
        const auto it = std::find_if(refs.begin(), refs.end(), [&](const auto& ref) { return ref.path == path; });
        return it != refs.end() ? std::string(it->feature) : std::string("—");
    };
    CHECK(feature("assets/audio/sounds/thunder.ogg") == "weather");
    CHECK(feature("assets/enemies/slime.png") == "battle");
    CHECK(feature("assets/parallax/sky.png") == "parallax");
    CHECK(feature("assets/audio/soundfonts/default.sf2") == "midi"); // M15d
    CHECK(feature("assets/characters/hero.png").empty());

    const std::vector<std::string> before = build::selectGameFiles(game, refs, "game.rccfrg", false, "build/").files;
    CHECK(contains(before, "assets/audio/sounds/thunder.ogg"));
    CHECK(contains(before, "plugins/daynight-grade/shaders/grade.spv"));
    game.project.features.weather = false;
    game.project.features.battle = false;
    game.project.features.parallax = false;
    game.project.features.pluginShaders = false;
    game.project.features.midi = false;
    const build::GameFiles off = build::selectGameFiles(game, refs, "game.rccfrg", false, "build/");
    CHECK_FALSE(contains(off.files, "assets/audio/sounds/thunder.ogg"));
    CHECK_FALSE(contains(off.unused, "assets/audio/sounds/thunder.ogg")); // не «без ссылок»: нужен выключенному
    CHECK(off.disabled.at("assets/audio/sounds/thunder.ogg") == "weather");
    CHECK(off.disabled.at("assets/enemies/slime.png") == "battle");
    CHECK(off.disabled.at("assets/audio/soundfonts/default.sf2") == "midi");
    CHECK_FALSE(contains(off.files, "assets/audio/soundfonts/default.sf2"));
    CHECK(contains(before, "assets/audio/soundfonts/default.sf2"));
    CHECK_FALSE(contains(off.files, "assets/enemies/slime.png"));
    CHECK_FALSE(contains(off.files, "assets/parallax/sky.png"));
    CHECK_FALSE(contains(off.files, "plugins/daynight-grade/shaders/grade.spv"));
    CHECK_FALSE(contains(off.files, "plugins/daynight-grade/shaders/grade_lut.png"));
    CHECK(contains(off.files, "plugins/daynight-grade/main.js")); // плагин сам — остаётся
    CHECK(contains(off.files, "assets/characters/hero.png"));
    CHECK(off.files.size() < before.size());
    // Плагины выключены — ни одного файла plugins/; «весь проект» берёт всё как прежде.
    game.project.features.plugins = false;
    const build::GameFiles noPlugins = build::selectGameFiles(game, refs, "game.rccfrg", false, "build/");
    CHECK(std::none_of(noPlugins.files.begin(), noPlugins.files.end(),
                       [](const std::string& file) { return file.starts_with("plugins/"); }));
    const build::GameFiles all = build::selectGameFiles(game, refs, "game.rccfrg", true, "build/");
    CHECK(contains(all.files, "assets/audio/sounds/thunder.ogg"));
    CHECK(contains(all.files, "plugins/chatter/main.js"));
}

TEST_CASE("Ярлык и скрипт установки Linux") {
    const std::string desktop =
        build::linuxDesktopFile("Енот на лугу", "meadow-demo", "dev.raccoonforge.game.meadow_demo");
    CHECK(desktop.find("Exec=\"@DIR@/meadow-demo\"") != std::string::npos);
    CHECK(desktop.find("StartupWMClass=dev.raccoonforge.game.meadow_demo") != std::string::npos);
    const std::string script = build::linuxInstallScript("meadow-demo", "dev.raccoonforge.game.meadow_demo", "Енот");
    CHECK(script.starts_with("#!/bin/sh\n"));
    CHECK(script.find("chmod +x \"$DIR/meadow-demo\"") != std::string::npos);
    CHECK(script.find('\r') == std::string::npos);
}

TEST_CASE("Сборка демо под Windows и Linux: архив загружается движком") {
    const std::filesystem::path dir = tempDir("rccfrg_build_tests");
    // Плеер Linux — любой файл (сборщик его только копирует), Windows — образец tiny.exe.
    const std::string fakePlayer = (dir / "rccfrg-player").string();
    {
        std::ofstream out(fakePlayer, std::ios::binary);
        out << "ELF";
    }
    build::BuildOptions options;
    options.projectFile = kDemo + "game.rccfrg";
    options.outDir = (dir / "out").string();
    options.platforms = {build::Platform::Windows, build::Platform::Linux};
    options.resources.windowsPlayer = kData + "tiny.exe";
    options.resources.linuxPlayer = fakePlayer;
    std::vector<std::string> log;
    const build::BuildResult result = build::buildGame(options, [&](const std::string& line) { log.push_back(line); });
    std::string all;
    for (const std::string& line : log) {
        all += line + "\n";
    }
    INFO(all);
    REQUIRE(result.ok);
    const std::string out = (dir / "out").string() + "/";
    CHECK(core::fileExists(out + "meadow-demo-windows/meadow-demo.exe"));
    CHECK(core::fileExists(out + "meadow-demo-windows/game.rccpak"));
    CHECK(core::fileExists(out + "meadow-demo-windows/licenses/LICENSES.md"));
    CHECK(core::fileExists(out + "meadow-demo-windows/licenses/assets/fonts/OFL.txt"));
    CHECK(core::fileExists(out + "meadow-demo-linux/meadow-demo"));
    CHECK(core::fileExists(out + "meadow-demo-linux/install.sh"));
    CHECK(core::fileExists(out + "meadow-demo-linux/meadow-demo.desktop"));
    CHECK(core::fileExists(out + "build-report.md"));
    CHECK_FALSE(core::fileExists(out + ".game.rccpak"));

    std::string error;
    const auto exe = build::readExeResources(readBytes(out + "meadow-demo-windows/meadow-demo.exe"), error);
    REQUIRE_MESSAGE(exe, error);
    CHECK(exe->fileDescription == "Енот на лугу");

    // Архив: файлы игры и лицензии; загрузка игры движком из смонтированного архива.
    const std::string archive = out + "meadow-demo-linux/game.rccpak";
    {
        const auto pak = core::PakArchive::open(archive, error);
        REQUIRE_MESSAGE(pak, error);
        CHECK(pak->find("game.rccfrg") != nullptr);
        CHECK(pak->find("assets/characters/hero.png") != nullptr);
        CHECK(pak->find("assets/system/icon.png") != nullptr);
        CHECK(pak->find("licenses/LICENSES.md") != nullptr);
        CHECK(pak->find("plugins/chatter/rccfrg.d.ts") == nullptr);
    } // на Windows открытый файл не удалить
    REQUIRE(core::mountArchive("project", archive, error));
    const data::LoadResult<gameplay::GameData> game = gameplay::loadGameData("project://game.rccfrg");
    CHECK_MESSAGE(game.ok(), game.error);
    if (game) {
        CHECK(game.value->text(game.value->project.title) == "Енот на лугу");
        CHECK(gameplay::loadMap(*game.value, game.value->project.startMap).ok());
    }
    core::unmount("project");

    // Папка сборки внутри проекта не попадает в «весь проект»; сама папка проекта — нельзя.
    options.outDir = kDemo;
    log.clear();
    CHECK_FALSE(build::buildGame(options, [&](const std::string& line) { log.push_back(line); }).ok);
    std::filesystem::remove_all(dir);
}

TEST_CASE("Папка сборки для редактора — путь на диске, а не project:// (сборщик — отдельная программа)") {
    const test::TempFolder folder("rccfrg-build-outdir");
    std::filesystem::create_directories(folder.path());
    REQUIRE(core::mountDirectory("project", core::utf8Path(folder.path())));
    const data::ProjectPaths paths("project://");
    // По умолчанию — build/ в папке проекта; в схеме project:// сборщик её не нашёл бы.
    const std::string dir = build::buildOutDir(paths, {});
    CHECK_FALSE(core::isVirtualPath(dir));
    CHECK(core::fsPath(dir).lexically_normal() == (folder.path() / "build").lexically_normal());
    // Выбранная папка — как есть; виртуальная — тоже путем на диске.
    CHECK(build::buildOutDir(paths, "D:/games/out") == "D:/games/out");
    CHECK(build::buildOutDir(paths, "project://out") == core::realPath("project://out"));
    CHECK_FALSE(core::isVirtualPath(build::buildOutDir(paths, "project://out")));
    core::unmount("project");
}
